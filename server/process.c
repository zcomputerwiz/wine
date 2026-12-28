/*
 * Server-side process management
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
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <string.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/types.h>
#include <sys/time.h>
#include <sys/socket.h>
#include <unistd.h>
#include <poll.h>
#ifdef HAVE_SYS_PARAM_H
# include <sys/param.h>
#endif
#ifdef HAVE_SYS_QUEUE_H
# include <sys/queue.h>
#endif
#ifdef HAVE_SYS_SYSCTL_H
# include <sys/sysctl.h>
#endif
#ifdef HAVE_SYS_USER_H
# define thread __unix_thread
# include <sys/user.h>
# undef thread
#endif
#ifdef HAVE_LIBPROCSTAT
# include <libprocstat.h>
#endif

#include "ntstatus.h"
#include "winternl.h"
#include "ddk/wdm.h"

#include "file.h"
#include "handle.h"
#include "process.h"
#include "thread.h"
#include "request.h"
#include "user.h"
#include "security.h"
#include "e1s_profile.h"
#include "e1s_token.h"
#include "sysrun.h"
#include "session0.h"
#include "wine/wex_session0.h"

/* process object */

static struct list process_list = LIST_INIT(process_list);
static struct list e1s_profile_processes = LIST_INIT(e1s_profile_processes);

/* E1-S18e R8 (docs/E1_S18E_R8_SPEC.md section 3): a credentials dialog created by the verified broker
 * is protected from creation. Only the broker and the dialog itself may hold handles to the dialog, its
 * threads and the four ends of its two pipes; nothing else can open, duplicate or inherit them. */
static struct list wex_dialogs = LIST_INIT(wex_dialogs);

static void wex_dialog_unprotect( struct process *process )
{
    unsigned int i;

    if (!process->wex_creator) return;
    list_remove( &process->wex_dialog_entry );
    list_init( &process->wex_dialog_entry );
    for (i = 0; i < ARRAY_SIZE(process->wex_protected); i++)
    {
        if (process->wex_protected[i]) release_object( process->wex_protected[i] );
        process->wex_protected[i] = NULL;
    }
    release_object( process->wex_creator );
    process->wex_creator = NULL;
}

/* may a handle to obj be created in dst (NULL: a global handle)? */
int wex_handle_allowed( struct process *dst, struct object *obj )
{
    struct process *dialog;
    unsigned int i;

    LIST_FOR_EACH_ENTRY( dialog, &wex_dialogs, struct process, wex_dialog_entry )
    {
        int hit = obj == &dialog->obj || thread_of_process( obj, dialog );
        for (i = 0; !hit && i < ARRAY_SIZE(dialog->wex_protected); i++) hit = obj == dialog->wex_protected[i];
        if (hit && dst != dialog && dst != dialog->wex_creator)
        {
#ifdef WEX_R8_SERVER_TEST
            fprintf( stderr, "wex-r8: refused a handle to dialog %04x for %04x\n", dialog->id, dst ? dst->id : 0 );
#endif
            return 0;
        }
    }
    return 1;
}

/* The broker passes exactly the dialog's read end (FILE_GENERIC_READ) and write end (FILE_GENERIC_WRITE)
 * of two distinct anonymous pipes it created, and nobody else holds a handle to any of the four ends.
 * On success objs[] holds the four ends (references taken). */
static int wex_dialog_pipes_valid( struct process *broker, const obj_handle_t *handles, struct object *objs[4] )
{
    struct object *pipe[2];
    unsigned int i, access[2];

    memset( objs, 0, 4 * sizeof(*objs) );
    for (i = 0; i < 2; i++)
    {
        if (!(objs[i] = get_handle_obj( broker, handles[i], 0, NULL ))) goto fail;
        access[i] = get_handle_access( broker, handles[i] );
        if (!named_pipe_anonymous_end( objs[i], broker, &objs[i + 2], &pipe[i] )) goto fail;
    }
    if (pipe[0] == pipe[1] || access[0] != FILE_GENERIC_READ || access[1] != FILE_GENERIC_WRITE) goto fail;
    if (handles_held_elsewhere( broker, objs, 4 )) goto fail;
    return 1;
fail:
    for (i = 0; i < 4; i++) if (objs[i]) release_object( objs[i] );
    memset( objs, 0, 4 * sizeof(*objs) );
    clear_error();
    return 0;
}

/* R8 step 3b: the kernel attaches the sender's credentials and a pidfd to every fd transfer on the
 * server end of the dialog's process socket, so receive_fd can pin the dialog's own loader. Set and
 * checked before the dialog process exists; failure denies the creation. */
#ifdef WEX_E1S6_TRANSPORT_TEST
int wex_dialog_pass_credentials( int fd )
#else
static int wex_dialog_pass_credentials( int fd )
#endif
{
    int on = 1, value = 0;
    socklen_t len = sizeof(value);

    if (setsockopt( fd, SOL_SOCKET, SO_PASSCRED, &on, sizeof(on) ) ||
        getsockopt( fd, SOL_SOCKET, SO_PASSCRED, &value, &len ) || !value) return 0;
    value = 0;
    len = sizeof(value);
    return !setsockopt( fd, SOL_SOCKET, SO_PASSPIDFD, &on, sizeof(on) ) &&
           !getsockopt( fd, SOL_SOCKET, SO_PASSPIDFD, &value, &len ) && value;
}

#ifdef WEX_E1S6_TRANSPORT_TEST
int process_pin_matches( struct process *process )
{
    return process && process->wex_pin_pidfd != -1 &&
           process->unix_pid != -1 &&
           pidfd_pid( process->wex_pin_pidfd ) == process->wex_pin_pid &&
           process->wex_pin_pid == process->unix_pid;
}

int process_unstarted_suspended( struct process *process )
{
    struct thread *thread;

    if (process->e1s_profile_dead || process->is_terminating || !process->running_threads ||
        process->startup_state == STARTUP_ABORTED) return 0;
    if (!process->e1s_profile_unstarted || process->startup_state != STARTUP_DONE ||
        process->running_threads != 1 || list_empty( &process->thread_list )) return 0;
    thread = LIST_ENTRY( list_head( &process->thread_list ), struct thread, proc_entry );
    if (list_next( &process->thread_list, &thread->proc_entry ) || thread->state == TERMINATED ||
        !thread->suspend) return 0;
    return 1;
}
#endif
static int running_processes, user_processes;
static struct event *shutdown_event;           /* signaled when shutdown starts */
static struct timeout_user *shutdown_timeout;  /* timeout for server shutdown */
static int shutdown_stage;  /* current stage in the shutdown process */

static const WCHAR process_name[] = {'P','r','o','c','e','s','s'};

struct type_descr process_type =
{
    { process_name, sizeof(process_name) },   /* name */
    PROCESS_ALL_ACCESS,                       /* valid_access */
    {                                         /* mapping */
        STANDARD_RIGHTS_READ | PROCESS_VM_READ | PROCESS_QUERY_INFORMATION,
        STANDARD_RIGHTS_WRITE | PROCESS_SUSPEND_RESUME | PROCESS_SET_INFORMATION | PROCESS_SET_QUOTA
        | PROCESS_CREATE_PROCESS | PROCESS_DUP_HANDLE | PROCESS_VM_WRITE | PROCESS_VM_OPERATION
        | PROCESS_CREATE_THREAD,
        STANDARD_RIGHTS_EXECUTE | SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE,
        PROCESS_ALL_ACCESS
    },
};

static void process_dump( struct object *obj, int verbose );
static struct object *process_get_sync( struct object *obj );
static struct security_descriptor *process_get_sd( struct object *obj );
static void process_poll_event( struct fd *fd, int event );

unsigned int default_session_id = 1;
/* B244: the process that may set the user shared data's static fields: the server's first process created without
 * a parent, or, if that one dies before setting them, the next parentless process (usd_offer_sender says which may
 * be). Held as the object, not its id:
 * ids are reused. */
struct process *usd_sender;
int usd_set;                       /* the static fields have been set */
int usd_version_set;               /* the version fields have been set: no further right is granted or honoured */
static process_id_t usd_orphan;    /* a designated sender that died before setting them, until the next one exists */

static void usd_sender_gone( struct process *process )
{
    if (process != usd_sender) return;
    usd_sender = NULL;
    if (!usd_set) usd_orphan = process->id;
}

/* B244: make a new process the sender if there is none yet. Only a plain parentless process, or one admitted through
 * root's launch capability (LocalSystem), may be offered: never a registry channel of a user's program, nor a program
 * admitted through a process's launch capability, which run with lesser tokens */
void usd_offer_sender( struct process *process )
{
    if (usd_set || usd_sender) return;
    usd_sender = process;
    if (usd_orphan)
        fprintf( stderr, "wineserver: first process %04x exited before setting the user shared data; %04x will\n",
                 usd_orphan, process->id );
    usd_orphan = 0;
}
static struct list *process_get_kernel_obj_list( struct object *obj );
static void process_destroy( struct object *obj );
static void terminate_process( struct process *process, struct thread *skip, int exit_code );

static const struct object_ops process_ops =
{
    .size                = sizeof(struct process),
    .type                = &process_type,
    .dump                = process_dump,
    .get_sync            = process_get_sync,
    .map_access          = process_map_access,
    .get_sd              = process_get_sd,
    .get_kernel_obj_list = process_get_kernel_obj_list,
    .destroy             = process_destroy,
};

static const struct fd_ops process_fd_ops =
{
    .poll_event = process_poll_event,
};

/* process startup info */

struct startup_info
{
    struct object               obj;            /* object header */
    struct object              *sync;           /* sync object for wait/signal */
    struct process             *process;        /* created process */
    data_size_t                 info_size;      /* size of startup info */
    data_size_t                 data_size;      /* size of whole startup data */
    struct startup_info_data   *data;           /* data for startup info */
};

static void startup_info_dump( struct object *obj, int verbose );
static struct object *startup_info_get_sync( struct object *obj );
static void startup_info_destroy( struct object *obj );

static const struct object_ops startup_info_ops =
{
    .size     = sizeof(struct startup_info),
    .type     = &no_type,
    .dump     = startup_info_dump,
    .get_sync = startup_info_get_sync,
    .destroy  = startup_info_destroy,
};

/* job object */

static const WCHAR job_name[] = {'J','o','b'};

struct type_descr job_type =
{
    { job_name, sizeof(job_name) },   /* name */
    JOB_OBJECT_ALL_ACCESS,            /* valid_access */
    {                                 /* mapping */
        STANDARD_RIGHTS_READ | JOB_OBJECT_QUERY,
        STANDARD_RIGHTS_WRITE | JOB_OBJECT_TERMINATE | JOB_OBJECT_SET_ATTRIBUTES | JOB_OBJECT_ASSIGN_PROCESS,
        STANDARD_RIGHTS_EXECUTE | SYNCHRONIZE,
        JOB_OBJECT_ALL_ACCESS
    },
};

static void job_dump( struct object *obj, int verbose );
static bool job_init( struct object *obj, const void *init_data );
static struct object *job_get_sync( struct object *obj );
static int job_close_handle( struct object *obj, struct process *process, obj_handle_t handle );
static void job_destroy( struct object *obj );

struct job
{
    struct object        obj;               /* object header */
    struct object       *sync;              /* sync object for wait/signal */
    struct list          process_list;      /* list of processes */
    int                  num_processes;     /* count of running processes */
    int                  total_processes;   /* count of processes which have been assigned */
    unsigned int         limit_flags;       /* limit flags */
    int                  terminating;       /* job is terminating */
    int                  terminated;        /* B241: TerminateJobObject ran: launch capabilities admit no more into it */
    struct completion   *completion_port;   /* associated completion port */
    apc_param_t          completion_key;    /* key to send with completion messages */
    struct job          *parent;
    struct list          parent_job_entry;  /* list entry for parent job */
    struct list          child_job_list;    /* list of child jobs */
};

static const struct object_ops job_ops =
{
    .size         = sizeof(struct job),
    .type         = &job_type,
    .dump         = job_dump,
    .init         = job_init,
    .get_sync     = job_get_sync,
    .close_handle = job_close_handle,
    .destroy      = job_destroy,
};

static struct job *get_job_obj( struct process *process, obj_handle_t handle, unsigned int access )
{
    return (struct job *)get_handle_obj( process, handle, access, &job_ops );
}

static void add_job_completion( struct job *job, apc_param_t msg, apc_param_t pid )
{
    if (job->completion_port)
        add_completion( job->completion_port, job->completion_key, pid, STATUS_SUCCESS, msg, NULL );
}

static void add_job_completion_existing_processes( struct job *job, struct job *completion_job )
{
    struct process *process;
    struct job *j;

    assert( completion_job->obj.ops == &job_ops );

    LIST_FOR_EACH_ENTRY( j, &job->child_job_list, struct job, parent_job_entry )
    {
        add_job_completion_existing_processes( j, completion_job );
    }

    LIST_FOR_EACH_ENTRY( process, &job->process_list, struct process, job_entry )
    {
        if (process->running_threads)
            add_job_completion( completion_job, JOB_OBJECT_MSG_NEW_PROCESS, get_process_id( process ));
    }
}

static int process_in_job( struct job *job, struct process *process )
{
    struct job *j;

    LIST_FOR_EACH_ENTRY( j, &job->child_job_list, struct job, parent_job_entry )
    {
        assert( j->parent == job );
        if (process_in_job( j, process )) return 1;
    }
    return process->job == job;
}

static process_id_t *get_job_pids( struct job *job, process_id_t *pids, process_id_t *end )
{
    struct process *process;
    struct job *j;

    LIST_FOR_EACH_ENTRY( j, &job->child_job_list, struct job, parent_job_entry )
        pids = get_job_pids( j, pids, end );

    LIST_FOR_EACH_ENTRY( process, &job->process_list, struct process, job_entry )
    {
        if (pids == end) break;
        if (process->end_time) continue;  /* skip processes that ended */
        *pids++ = process->id;
    }

    return pids;
}

static void add_job_process( struct job *job, struct process *process )
{
    struct job *j, *common_parent;
    process_id_t pid;

    if (job == process->job) return;

    if ((common_parent = process->job))
    {
        if (job->parent)
        {
            for (j = job->parent; j; j = j->parent)
                if (j == common_parent) break;

            if (j != common_parent)
            {
                /* Job already has parent and the process is not in the job's chain. */
                set_error( STATUS_ACCESS_DENIED );
                return;
            }
            /* process->job is referenced in the job->parent chain. */
            release_object( process->job );
        }
        else
        {
            if (job->total_processes)
            {
                set_error( STATUS_ACCESS_DENIED );
                return;
            }
            /* transfer reference. */
            job->parent = process->job;
            list_add_tail( &job->parent->child_job_list, &job->parent_job_entry );
        }
        list_remove( &process->job_entry );
    }
    process->job = (struct job *)grab_object( job );
    list_add_tail( &job->process_list, &process->job_entry );

    pid = get_process_id( process );
    for (j = job; j != common_parent; j = j->parent)
    {
        j->num_processes++;
        j->total_processes++;
        add_job_completion( j, JOB_OBJECT_MSG_NEW_PROCESS, pid );
    }
}

/* called when a process has terminated, allow one additional process */
/* B241: a program admitted through a launch capability joins the issuer's job, as the issuer's child would */
void process_join_job( struct process *process, struct object *job )
{
    add_job_process( (struct job *)job, process );  /* a new process has no job yet: this cannot fail */
}

/* B241 R2: a job that is being or has been terminated (it, or a job above it): no admission joins it */
int process_job_ended( struct object *obj )
{
    struct job *job;

    for (job = (struct job *)obj; job; job = job->parent)
        if (job->terminating || job->terminated) return 1;
    return 0;
}

static void release_job_process( struct process *process )
{
    struct job *job = process->job;

    while (job)
    {
        assert( job->num_processes );
        job->num_processes--;

        if (!job->terminating)
            add_job_completion( job, JOB_OBJECT_MSG_EXIT_PROCESS, get_process_id(process) );

        if (!job->num_processes)
            add_job_completion( job, JOB_OBJECT_MSG_ACTIVE_PROCESS_ZERO, 0 );

        job = job->parent;
    }
}

static void terminate_job( struct job *job, int exit_code )
{
    struct process *process, *next_process;
    struct job *j, *next_job;

    LIST_FOR_EACH_ENTRY_SAFE( j, next_job, &job->child_job_list, struct job, parent_job_entry )
    {
        assert( j->parent == job );

        grab_object( j );
        terminate_job( j, exit_code );
        release_object( j );
    }

    job->terminating = 1;
    job->terminated = 1;
    LIST_FOR_EACH_ENTRY_SAFE( process, next_process, &job->process_list, struct process, job_entry )
    {
        assert( process->job == job );
        if (process->running_threads) terminate_process( process, NULL, exit_code );
    }
    job->terminating = 0;
    signal_sync( job->sync );
}

static int job_close_handle( struct object *obj, struct process *process, obj_handle_t handle )
{
    struct job *job = (struct job *)obj;
    assert( obj->ops == &job_ops );

    if (obj->handle_count == 1)  /* last handle */
    {
        if (job->limit_flags & JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE)
            terminate_job( job, 0 );
    }
    return 1;
}

static void job_destroy( struct object *obj )
{
    struct job *job = (struct job *)obj;
    assert( obj->ops == &job_ops );

    assert( !job->num_processes );
    assert( list_empty( &job->process_list ));
    assert( list_empty( &job->child_job_list ));

    if (job->completion_port) release_object( job->completion_port );
    if (job->parent)
    {
        list_remove( &job->parent_job_entry );
        release_object( job->parent );
    }

    if (job->sync) release_object( job->sync );
}

static void job_dump( struct object *obj, int verbose )
{
    struct job *job = (struct job *)obj;
    assert( obj->ops == &job_ops );
    fprintf( stderr, "Job processes=%d child_jobs=%d parent=%p\n",
             list_count(&job->process_list), list_count(&job->child_job_list), job->parent );
}

static bool job_init( struct object *obj, const void *init_data )
{
    struct job *job = (struct job *)obj;

    if (!(job->sync = create_internal_sync( 1, 0 ))) return false;

    job->num_processes = 0;
    job->total_processes = 0;
    job->limit_flags = 0;
    job->terminating = 0;
    job->terminated = 0;
    job->completion_port = NULL;
    job->completion_key = 0;
    job->parent = NULL;
    list_init( &job->process_list );
    list_init( &job->child_job_list );
    return true;
}

static struct object *job_get_sync( struct object *obj )
{
    struct job *job = (struct job *)obj;
    assert( obj->ops == &job_ops );
    return grab_object( job->sync );
}

struct ptid_entry
{
    void        *ptr;   /* entry ptr */
    unsigned int next;  /* next free entry */
};

static struct ptid_entry *ptid_entries;     /* array of ptid entries, by slot */
static unsigned int used_ptid_entries;      /* number of slots in use */
static unsigned int alloc_ptid_entries;     /* number of allocated slots */
static unsigned int next_free_ptid;         /* next free slot + 1, 0 for none */
static unsigned int last_free_ptid;         /* last free slot + 1, 0 for none */
static unsigned int num_free_ptids;         /* number of free ptids */

static void kill_all_processes(void);

#define PTID_OFFSET 8  /* offset for first ptid value */

/* WineExplorer R6 (docs/SESSION0_PROCESS_IDS.md): with session 0 the ids come from blocks that session 0 leases to
 * each server (block 0 is session 0's own), so the ids of different servers never meet. Slot s is then index
 * blocks[s / WEX_ID_BLOCK_SIZE] * WEX_ID_BLOCK_SIZE + s % WEX_ID_BLOCK_SIZE; without blocks it is s + PTID_OFFSET,
 * as in stock Wine. */
#define PTID_MAX_BLOCKS 64
static unsigned int ptid_blocks[PTID_MAX_BLOCKS];
static unsigned int ptid_block_count;

static unsigned int index_from_ptid(unsigned int id) { return id / 4; }
static unsigned int ptid_from_index(unsigned int index) { return index * 4; }

static unsigned int index_of_slot( unsigned int slot )
{
    if (!ptid_block_count) return slot + PTID_OFFSET;
    return ptid_blocks[slot / WEX_ID_BLOCK_SIZE] * WEX_ID_BLOCK_SIZE + slot % WEX_ID_BLOCK_SIZE;
}

/* the slot in use of an index; 0 when the index is not one of this server's */
static int slot_of_index( unsigned int index, unsigned int *slot )
{
    unsigned int i;

    if (!ptid_block_count)
    {
        if (index < PTID_OFFSET) return 0;
        *slot = index - PTID_OFFSET;
        return *slot < used_ptid_entries;
    }
    for (i = 0; i < ptid_block_count; i++)
    {
        if (ptid_blocks[i] != index / WEX_ID_BLOCK_SIZE) continue;
        *slot = i * WEX_ID_BLOCK_SIZE + index % WEX_ID_BLOCK_SIZE;
        return *slot < used_ptid_entries;
    }
    return 0;
}

/* R6: one more block of ids (block 0: session 0's own, whose first PTID_OFFSET indices stay unused as in stock
 * Wine). The first one only before any id was given out. 1 when it was added. */
int ptid_add_block( unsigned int block )
{
    unsigned int count = (ptid_block_count + 1) * WEX_ID_BLOCK_SIZE;
    struct ptid_entry *entries;

    if (ptid_block_count >= PTID_MAX_BLOCKS || block >= WEX_ID_BLOCK_COUNT) return 0;
    if (!ptid_block_count && used_ptid_entries) return 0;  /* the stock numbering is in use */
    if (ptid_block_count && !block) return 0;
    if (!(entries = realloc( ptid_entries, count * sizeof(*entries) ))) return 0;
    memset( entries + ptid_block_count * WEX_ID_BLOCK_SIZE, 0, WEX_ID_BLOCK_SIZE * sizeof(*entries) );
    ptid_entries = entries;
    alloc_ptid_entries = count;
    if (!ptid_block_count && !block) used_ptid_entries = PTID_OFFSET;
    ptid_blocks[ptid_block_count++] = block;
    return 1;
}

/* the i-th block of ids this server holds; 0 after the last (and for session 0's block 0) */
unsigned int ptid_block( unsigned int i )
{
    return i < ptid_block_count ? ptid_blocks[i] : 0;
}

/* allocate a new process or thread id */
unsigned int alloc_ptid( void *ptr )
{
    unsigned int slot;

    if (used_ptid_entries < alloc_ptid_entries)
        slot = used_ptid_entries++;
    else if (next_free_ptid && num_free_ptids >= 256)
    {
        slot = next_free_ptid - 1;
        if (!(next_free_ptid = ptid_entries[slot].next)) last_free_ptid = 0;
        num_free_ptids--;
    }
    else if (ptid_block_count)  /* R6: another block of ids from session 0 */
    {
        unsigned int block = ptid_block_count < PTID_MAX_BLOCKS ? session0_new_id_block( 0 ) : 0;

        if (block && ptid_add_block( block )) slot = used_ptid_entries++;
        else if (next_free_ptid)  /* no more blocks: a freed id sooner than usual */
        {
            slot = next_free_ptid - 1;
            if (!(next_free_ptid = ptid_entries[slot].next)) last_free_ptid = 0;
            num_free_ptids--;
        }
        else
        {
            set_error( STATUS_NO_MEMORY );
            return 0;
        }
    }
    else  /* need to grow the array */
    {
        unsigned int count = alloc_ptid_entries + (alloc_ptid_entries / 2);
        struct ptid_entry *entries;

        if (!count) count = 512;
        if (!(entries = realloc( ptid_entries, count * sizeof(*entries) )))
        {
            set_error( STATUS_NO_MEMORY );
            return 0;
        }
        ptid_entries = entries;
        alloc_ptid_entries = count;
        slot = used_ptid_entries++;
    }

    ptid_entries[slot].ptr = ptr;
    return ptid_from_index( index_of_slot( slot ));
}

/* free a process or thread id */
void free_ptid( unsigned int id )
{
    unsigned int slot;

    if (!slot_of_index( index_from_ptid( id ), &slot )) return;
    ptid_entries[slot].ptr  = NULL;
    ptid_entries[slot].next = 0;

    /* append to end of free list so that we don't reuse it too early */
    if (last_free_ptid) ptid_entries[last_free_ptid - 1].next = slot + 1;
    else next_free_ptid = slot + 1;
    last_free_ptid = slot + 1;
    num_free_ptids++;
}

/* E1-S18e R8: call cb for every process object that has an id, including processes without
 * running threads (process_list only holds those with threads); stop and return 1 when cb does */
int any_process( int (*cb)(struct process *, void *), void *user )
{
    unsigned int i;

    for (i = 0; i < used_ptid_entries; i++)
    {
        struct object *obj = ptid_entries[i].ptr;
        if (obj && obj->ops == &process_ops && cb( (struct process *)obj, user )) return 1;
    }
    return 0;
}

/* retrieve the pointer corresponding to a process or thread id */
void *get_ptid_entry( unsigned int id )
{
    unsigned int slot;

    if (!slot_of_index( index_from_ptid( id ), &slot )) return NULL;
    return ptid_entries[slot].ptr;
}

/* return the main thread of the process */
struct thread *get_process_first_thread( struct process *process )
{
    struct thread *thread;

    LIST_FOR_EACH_ENTRY( thread, &process->thread_list, struct thread, proc_entry )
        if (!thread->is_system) return thread;
    return NULL;
}

/* B369: a starting process's loader opens are judged as its creator's token (confined_startup_open) only while no other
 * process can change it. A handle that may do more than query it (write its memory, make threads in it, change its
 * state), held by any process but itself and its creator, ends that: from then on its own token decides, so it may fail
 * to start, never read more than that token may. The creator holds a full handle from the start anyway (the reply of
 * new_process), so its further handles change nothing: a debugger, a launcher or a broker that starts a program and
 * opens it again keeps the rule. A handle the creator gives to another process (a duplicate) ends it. */
static void startup_rule_end( struct process *process )
{
    if (process->startup_token) release_object( process->startup_token );
    if (process->startup_creator) release_object( process->startup_creator );
    process->startup_token = NULL;
    process->startup_creator = NULL;
}

void process_startup_handle_given( struct object *obj, struct process *holder, unsigned int access )
{
    static const unsigned int harmless = PROCESS_QUERY_INFORMATION | PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE |
                                         READ_CONTROL;
    struct process *process = (struct process *)obj;

    if (obj->ops != &process_ops || !process->startup_token || !(access & ~harmless)) return;
    if (holder == process || holder == process->startup_creator) return;
    startup_rule_end( process );
}

/* set the state of the process startup info */
static void set_process_startup_state( struct process *process, enum startup_state state )
{
    if (process->startup_state == STARTUP_IN_PROGRESS) process->startup_state = state;
    startup_rule_end( process );
    if (process->startup_info)
    {
        signal_sync( process->startup_info->sync );
        release_object( process->startup_info );
        process->startup_info = NULL;
    }
}

/* callback for server shutdown */
static void server_shutdown_timeout( void *arg )
{
    shutdown_timeout = NULL;
    if (!running_processes)
    {
        close_master_socket( 0 );
        return;
    }
    switch(++shutdown_stage)
    {
    case 1:  /* signal system processes to exit */
        if (debug_level) fprintf( stderr, "wineserver: shutting down\n" );
        if (shutdown_event) set_event( shutdown_event );
        shutdown_timeout = add_timeout_user( 2 * -TICKS_PER_SEC, server_shutdown_timeout, NULL );
        close_master_socket( 4 * -TICKS_PER_SEC );
        break;
    case 2:  /* now forcibly kill all processes (but still wait for SIGKILL timeouts) */
        kill_all_processes();
        break;
    }
}

/* forced shutdown, used for wineserver -k */
void shutdown_master_socket(void)
{
    kill_all_processes();
    shutdown_stage = 2;
    if (shutdown_timeout)
    {
        remove_timeout_user( shutdown_timeout );
        shutdown_timeout = NULL;
    }
    close_master_socket( 2 * -TICKS_PER_SEC );  /* for SIGKILL timeouts */
}

/* final cleanup once we are sure a process is really dead */
static void process_died( struct process *process )
{
    process->e1s_profile_dead = 1;
    if (debug_level) fprintf( stderr, "%04x: *process killed*\n", process->id );
    if (!process->is_system)
    {
        if (!--user_processes && !shutdown_stage && master_socket_timeout != TIMEOUT_INFINITE)
            shutdown_timeout = add_timeout_user( master_socket_timeout, server_shutdown_timeout, NULL );
    }
    release_object( process );
    if (!--running_processes && shutdown_stage) close_master_socket( 0 );
}

/* callback for process sigkill timeout */
static void process_sigkill( void *private )
{
    struct process *process = private;
    int signal = 0;

    process->sigkill_delay *= 2;
    if (process->sigkill_delay >= TICKS_PER_SEC / 2)
        signal = SIGKILL;

    if (!kill( process->unix_pid, signal ) && !signal)
        process->sigkill_timeout = add_timeout_user( -process->sigkill_delay, process_sigkill, process );
    else
    {
        process->sigkill_delay = TICKS_PER_SEC / 64;
        process->sigkill_timeout = NULL;
        process_died( process );
    }
}

/* start the sigkill timer for a process upon exit */
static void start_sigkill_timer( struct process *process )
{
    grab_object( process );
    if (process->unix_pid != -1)
        process->sigkill_timeout = add_timeout_user( -process->sigkill_delay, process_sigkill, process );
    else
        process_died( process );
}

/* B216 step 2, the review's N1: handles do not cross servers, so a launch that asks for its own standard handles
 * (STARTF_USESTDHANDLES: a service reading the child's output through a pipe) or passes an explicit handle list is
 * refused (STATUS_NOT_SUPPORTED, visible), never started without them. Inherited handles (bInheritHandles) are not
 * passed either; the child gets its own console or none, as CREATE_NEW_CONSOLE / CREATE_NO_WINDOW give. */
static int wex_launch_handles_refused( const struct startup_info_data *data, data_size_t handles_size )
{
    return handles_size || (data->flags & 0x100 /* STARTF_USESTDHANDLES */);
}

/* B216 step 2 (session0_xlaunch.c): end a launch's process that never ran (A1, or session 0's epoch ended) */
void end_launch_process( struct process *process )
{
    if (process->running_threads) terminate_process( process, NULL, STATUS_CANCELLED );
}

/* the token of the session's first program (the user's logon token, as the user's own programs have it): also what
 * the session's service manager starts a launch of session 0's with (B216 step 2, C3); NULL on failure */
struct token *session_logon_token(void)
{
    struct token *token = token_create_first_interactive( default_session_id );

    /* the registry is loaded before the first client connects, so the helper setting is known here */
    if (token && elevation_enforced())
    {
        /* Safe Mode, as Windows: User Account Control does not run, an administrator's token is not split and
         * is the full one (docs/SAFE_MODE_ELEVATED_DESKTOP.md); a standard user's is the standard token */
        if (user_is_administrator() && sysrun_safe_boot()) token_make_full( token );
        else
        {
            token_make_filtered( token );
            if (!user_is_administrator()) token_make_standard( token );
        }
    }
    return token;
}

/* create a new process */
/* if the function fails the fd is closed */
struct process *create_process( int fd, struct process *parent, unsigned int flags,
                                const struct startup_info_data *info,
                                const struct security_descriptor *sd, const obj_handle_t *handles,
                                unsigned int handle_count, struct token *token )
{
    struct process *process;

    if (!(process = alloc_object( &process_ops )))
    {
        close( fd );
        goto error;
    }
    list_init( &process->e1s_profile_entry );
    process->e1s_profile_dead = 0;
    process->e1s_profile_unstarted = 0;
    process->e1s_profile_thread_seen = 0;
    process->e1s_profile_issued = NULL;
    memset( process->e1s_profile_lease_id, 0, sizeof(process->e1s_profile_lease_id) );
    memset( process->e1s_profile_sid, 0, sizeof(process->e1s_profile_sid) );
    process->sync            = NULL;
    process->parent_id       = 0;
    process->debug_obj       = NULL;
    process->debug_event     = NULL;
    process->handles         = NULL;
    process->msg_fd          = NULL;
    process->sigkill_timeout = NULL;
    process->sigkill_delay   = TICKS_PER_SEC / 64;
    process->machine         = native_machine;
    process->page_size       = get_page_size();
    process->unix_pid        = -1;
    process->wex_broker_image = 0;
    process->wex_image_seen = 0;
    process->wex_dialog_image = 0;
    process->usd_version_right = 0;
    memset( &process->wex_broker_token_id, 0, sizeof(process->wex_broker_token_id) );
    process->wex_creator = NULL;
    process->protection = 0;
    process->pp_creator = NULL;
    memset( process->wex_protected, 0, sizeof(process->wex_protected) );
    list_init( &process->wex_dialog_entry );
    process->wex_pin_pidfd = -1;
    process->wex_pin_pid = -1;
    process->wex_pin_uid = -1;
    process->wex_registry_client = 0;
    process->wex_relay = NULL;
    process->wex_relay_cookies = 0;
    process->e1s6_broker_image = 0;
    process->e1s6_image_seen = 0;
    process->initial_creator = NULL;
    process->startup_token = NULL;
    process->startup_creator = NULL;
    process->e1s6_broker_generation = 0;
    process->e1s6_primary = NULL;
    memset( &process->e1s6_token_id, 0, sizeof(process->e1s6_token_id) );
    memset( &process->e1s6_modified_id, 0, sizeof(process->e1s6_modified_id) );
#ifdef WEX_E1S6_TRANSPORT_TEST
    process->e1s6_control_fd = -1;
#endif
    process->exit_code       = STILL_ACTIVE;
    process->running_threads = 0;
    process->user_threads    = 0;
    process->priority        = PROCESS_PRIOCLASS_NORMAL;
    process->base_priority   = 8;
    process->disable_boost   = 0;
    process->suspend         = 0;
    process->is_system       = 0;
    process->debug_children  = 1;
    process->is_terminating  = 0;
    process->imagelen        = 0;
    process->cmdline         = NULL;
    process->cmdlinelen      = 0;
    process->image           = NULL;
    process->job             = NULL;
    process->console         = NULL;
    process->startup_state   = STARTUP_IN_PROGRESS;
    process->startup_info    = NULL;
    process->idle_event      = NULL;
    process->peb             = 0;
    process->dir_cache       = NULL;
    process->winstation      = 0;
    process->desktop         = 0;
    process->token           = NULL;
    process->trace_data      = 0;
    process->user_handles      = 0;
    process->user_handles_peak = 0;
    process->icon_copies       = 0;
    process->gdi_handles_addr  = 0;
    process->peer_pid        = -1;
    process->peer_uid        = -1;
    process->peer_gid        = -1;
    /* sysrun_process_created sets these only for the system role's processes: left alone they kept a freed process's
     * bits, and a user's threads got a service's descriptor (B108) */
    process->sysrun_protected = 0;
    process->sysrun_account  = 0;
    process->sysrun_pending  = 0;
    if (sysrun_active)  /* the connection's credentials, never the unix_pid the client sends */
    {
        struct ucred cred;
        socklen_t len = sizeof(cred);
        if (!getsockopt( fd, SOL_SOCKET, SO_PEERCRED, &cred, &len ))
        {
            process->peer_pid = cred.pid;
            process->peer_uid = cred.uid;
            process->peer_gid = cred.gid;
        }
        /* The credentials of a new process's socket pair are only its maker's effective ids at that moment, and an elevated
         * program lowers its own (BXSRV-34, docs/ELEVATED_PROFILE.md 13.2 A). What counts is what this server knows of
         * the maker: the process that asks, not the parent that it names. sysrun_process_created takes it away again from
         * a process whose token does not keep the system group */
        if (parent && current)
        {
            process->peer_uid = current->process->peer_uid;
            process->peer_gid = current->process->peer_gid;
        }
    }
    process->rawinput_devices = NULL;
    process->rawinput_device_count = 0;
    process->rawinput_mouse  = NULL;
    process->rawinput_kbd    = NULL;
    process->views_tree.root = NULL;
    memset( &process->image_info, 0, sizeof(process->image_info) );
    list_init( &process->rawinput_entry );
    list_init( &process->kernel_object );
    list_init( &process->thread_list );
    list_init( &process->locks );
    list_init( &process->asyncs );
    list_init( &process->classes );
    list_init( &process->views );

    process->end_time = 0;

    if (sd && !default_set_sd( &process->obj, sd, OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION |
                               DACL_SECURITY_INFORMATION | SACL_SECURITY_INFORMATION ))
    {
        close( fd );
        goto error;
    }
    if (!(process->id = process->group_id = alloc_ptid( process )))
    {
        close( fd );
        goto error;
    }
    if (!(process->msg_fd = create_anonymous_fd( &process_fd_ops, fd, &process->obj, 0 ))) goto error;
    if (!(process->sync = create_internal_sync( 1, 0 ))) goto error;

    /* create the handle table */
    if (!parent && (flags & WEX_CREATE_REGISTRY_CLIENT))
    {
        /* system tier: a registry channel of a program in a user's session, with its described token */
        process->wex_registry_client = 1;
        process->handles = alloc_handle_table( process, 0 );
        process->token = token ? (struct token *)grab_object( token ) : NULL;
        process->affinity = ~0;
    }
    else if (!parent && (flags & WEX_CREATE_LAUNCH_CAP) && session0_server && token)
    {
        /* B241: a Unix program admitted through a launch capability, with its own copy of the capability's token
         * (the issuer's, or LocalSystem for root's: session0_launchcap.c) */
        process->handles = alloc_handle_table( process, 0 );
        process->token = (struct token *)grab_object( token );
        process->affinity = ~0;
    }
    else if (!parent && session0_server && session0_dev_mode())
    {
        /* B241 R3: development mode (WEX_SESSION0_DEV=1, which already trusts any peer of session 0's uid) admits a
         * master socket connection as before, as LocalSystem, so that the lab scripts drive it with plain wine */
        struct ucred cred = { -1, -1, -1 };
        socklen_t len = sizeof(cred);
        getsockopt( fd, SOL_SOCKET, SO_PEERCRED, &cred, &len );  /* for the log only */
        process->handles = alloc_handle_table( process, 0 );
        process->token = token_create_service( SERVICE_ACCOUNT_SYSTEM, default_session_id );
        if (process->token && !token_protect_system( process->token, 0 ))  /* R7: as a system process's */
        {
            release_object( process->token );
            process->token = NULL;
        }
        process->affinity = ~0;
        fprintf( stderr, "session0: development mode: pid %d admitted without a launch capability\n", (int)cred.pid );
    }
    else if (!parent && session0_server)
    {
        /* B241: a program that connected to session 0's master socket. It used to become LocalSystem whoever started
         * it (a LocalService script's "wine x" ran x as SYSTEM); it is refused now, never given a lesser token:
         * session 0's programs come through new_process, a launch capability or wex-s0-run */
        struct ucred cred = { -1, -1, -1 };
        socklen_t len = sizeof(cred);
        getsockopt( fd, SOL_SOCKET, SO_PEERCRED, &cred, &len );  /* for the log only: nothing is decided on it */
        fprintf( stderr, "session0: a program connected to the master socket without a launch capability (pid %d, "
                 "uid %d): refused\n", (int)cred.pid, (int)cred.uid );
        set_error( STATUS_ACCESS_DENIED );
        goto error;
    }
    else if (!parent)
    {
        process->handles = alloc_handle_table( process, 0 );
        process->token = session_logon_token();
        process->affinity = ~0;
    }
    else
    {
        obj_handle_t std_handles[3];

        std_handles[0] = info->hstdin;
        std_handles[1] = info->hstdout;
        std_handles[2] = info->hstderr;

        process->parent_id = parent->id;
        if (flags & PROCESS_CREATE_FLAGS_INHERIT_HANDLES)
            process->handles = copy_handle_table( process, parent, handles, handle_count, std_handles );
        else
            process->handles = alloc_handle_table( process, 0 );
        /* Note: for security reasons, starting a new process does not attempt
         * to use the current impersonation token for the new process */
        process->token = token_duplicate( token ? token : parent->token, TRUE, 0, NULL, NULL, 0, NULL, 0, FALSE );
        /* R7: the new primary token keeps the descriptor of the token it was made from (a service's, from
         * create_service_token; a system process's, from its parent) */
        if (process->token && !token_keep_descriptor( process->token, token ? token : parent->token ))
        {
            release_object( process->token );
            process->token = NULL;
        }
        if (token && token_e1s_account( token )) process->e1s_profile_issued = (struct token *)grab_object( token );
        process->affinity = parent->affinity;
    }
    if (!process->handles || !process->token) goto error;
    process->session_id = token_get_session_id( process->token );
    if (!sysrun_process_created( process, !parent )) goto error;
    /* B94: a process that neither its creator nor the system role gave a descriptor gets its token's, as on Windows;
     * while elevation is enforced (plain prefixes keep stock Wine, where it has none and anyone may open it) */
    if (!process->obj.sd && elevation_enforced() && !token_set_process_sd( &process->obj, process->token )) goto error;

    if (!e1s_profile_process_started( process->token )) goto error;
    list_add_tail( &e1s_profile_processes, &process->e1s_profile_entry );
    set_fd_events( process->msg_fd, POLLIN );  /* start listening to events */
    /* B244: an admission through a launch capability is offered by session0_launchcap.c, and only root's */
    if (!parent && !(flags & (WEX_CREATE_REGISTRY_CLIENT | WEX_CREATE_LAUNCH_CAP))) usd_offer_sender( process );
    /* B244: the version fields' right, on this child alone: the sender itself creates it (its own new_process, not
     * one for another parent) and asks for it, which its ntdll does only for its wineboot --init; never an admission
     * or a registry channel. Not inherited (a child of this child gets none) and not moved at a handover. None once
     * the fields are set: they are set once per server. */
    if (!usd_version_set && parent && parent == usd_sender && current && current->process == usd_sender &&
        (flags & NEW_PROCESS_WEX_USD_VERSION) && !(flags & (WEX_CREATE_REGISTRY_CLIENT | WEX_CREATE_LAUNCH_CAP)))
        process->usd_version_right = 1;
    return process;

 error:
    if (process) release_object( process );
    /* if we failed to start our first process, close everything down */
    if (!running_processes && master_socket_timeout != TIMEOUT_INFINITE) close_master_socket( 0 );
    return NULL;
}

/* get the process data size */
data_size_t get_process_startup_info_size( struct process *process )
{
    struct startup_info *info = process->startup_info;

    if (!info) return 0;
    return info->data_size;
}

/* destroy a process when its refcount is 0 */
static void process_destroy( struct object *obj )
{
    struct process *process = (struct process *)obj;
    usd_sender_gone( process );  /* B244: normally done when it died; a process that never started ends here */
    wex_dialog_unprotect( process );
    if (process->wex_pin_pidfd != -1) close( process->wex_pin_pidfd );
    list_remove( &process->e1s_profile_entry );
    assert( obj->ops == &process_ops );

    /* we can't have a thread remaining */
    assert( list_empty( &process->thread_list ));
    assert( list_empty( &process->asyncs ));

    assert( !process->sigkill_timeout );  /* timeout should hold a reference to the process */

    close_process_handles( process );
    set_process_startup_state( process, STARTUP_ABORTED );

    if (process->job)
    {
        list_remove( &process->job_entry );
        release_object( process->job );
    }
    if (process->console) release_object( process->console );
    if (process->msg_fd) release_object( process->msg_fd );
    if (process->idle_event) release_object( process->idle_event );
    if (process->id) free_ptid( process->id );
    if (process->token) release_object( process->token );
    if (process->e1s_profile_issued) release_object( process->e1s_profile_issued );
    if (process->initial_creator) release_object( process->initial_creator );
    if (process->startup_token) release_object( process->startup_token );
    if (process->startup_creator) release_object( process->startup_creator );
    if (process->e1s6_primary) release_object( process->e1s6_primary );
    if (process->pp_creator) release_object( process->pp_creator );
    session0_relay_release( process );
#ifdef WEX_E1S6_TRANSPORT_TEST
    if (process->e1s6_control_fd >= 0) close( process->e1s6_control_fd );
#endif
    if (process->sync) release_object( process->sync );
    list_remove( &process->rawinput_entry );
    free( process->rawinput_devices );
    free( process->dir_cache );
    free( process->image );
    free( process->cmdline );
}

/* dump a process on stdout for debugging purposes */
static void process_dump( struct object *obj, int verbose )
{
    struct process *process = (struct process *)obj;
    assert( obj->ops == &process_ops );

    fprintf( stderr, "Process id=%04x handles=%p\n", process->id, process->handles );
}

static struct object *process_get_sync( struct object *obj )
{
    struct process *process = (struct process *)obj;
    assert( obj->ops == &process_ops );
    return grab_object( process->sync );
}

/* also a process stand-in's (session0_xproc.c) */
unsigned int process_map_access( struct object *obj, unsigned int access )
{
    access = default_map_access( obj, access );
    if (access & PROCESS_QUERY_INFORMATION) access |= PROCESS_QUERY_LIMITED_INFORMATION;
    if (access & PROCESS_SET_INFORMATION) access |= PROCESS_SET_LIMITED_INFORMATION;
    if ((access & (PROCESS_VM_OPERATION | PROCESS_VM_WRITE)) == (PROCESS_VM_OPERATION | PROCESS_VM_WRITE))
        access |= PROCESS_QUERY_LIMITED_INFORMATION;
    return access;
}

static struct list *process_get_kernel_obj_list( struct object *obj )
{
    struct process *process = (struct process *)obj;
    return &process->kernel_object;
}

static struct security_descriptor *process_get_sd( struct object *obj )
{
    static struct security_descriptor *process_default_sd;

    if (obj->sd) return obj->sd;

    if (!process_default_sd)
    {
        struct ace *ace;
        struct acl *dacl;
        struct sid *sid;
        const struct sid *users_sid = security_server_users_sid();
        size_t users_sid_len = sid_len( users_sid );
        size_t admins_sid_len = sid_len( &builtin_admins_sid );
        size_t dacl_len = sizeof(*dacl) + 2 * sizeof(*ace) + users_sid_len + admins_sid_len;

        process_default_sd = mem_alloc( sizeof(*process_default_sd) + admins_sid_len + users_sid_len
                                    + dacl_len );
        process_default_sd->control   = SE_DACL_PRESENT;
        process_default_sd->owner_len = admins_sid_len;
        process_default_sd->group_len = users_sid_len;
        process_default_sd->sacl_len  = 0;
        process_default_sd->dacl_len  = dacl_len;
        sid = (struct sid *)(process_default_sd + 1);
        sid = copy_sid( sid, &builtin_admins_sid );
        copy_sid( sid, users_sid );

        dacl = (struct acl *)((char *)(process_default_sd + 1) + admins_sid_len + users_sid_len);
        dacl->revision = ACL_REVISION;
        dacl->pad1     = 0;
        dacl->size     = dacl_len;
        dacl->count    = 2;
        dacl->pad2     = 0;
        ace = set_ace( ace_first( dacl ), users_sid, ACCESS_ALLOWED_ACE_TYPE,
                       INHERIT_ONLY_ACE | CONTAINER_INHERIT_ACE, GENERIC_READ );
        set_ace( ace_next( ace ), &builtin_admins_sid, ACCESS_ALLOWED_ACE_TYPE, 0, PROCESS_ALL_ACCESS );
    }
    return process_default_sd;
}

static void process_poll_event( struct fd *fd, int event )
{
    struct process *process = get_fd_user( fd );
    assert( process->obj.ops == &process_ops );

    if (event & (POLLERR | POLLHUP)) kill_process( process, !process->is_terminating );
    else if (event & POLLIN) receive_fd( process );
}

static void startup_info_destroy( struct object *obj )
{
    struct startup_info *info = (struct startup_info *)obj;
    assert( obj->ops == &startup_info_ops );
    free( info->data );
    if (info->process) release_object( info->process );
    if (info->sync) release_object( info->sync );
}

static void startup_info_dump( struct object *obj, int verbose )
{
    struct startup_info *info = (struct startup_info *)obj;
    assert( obj->ops == &startup_info_ops );

    fputs( "Startup info", stderr );
    if (info->data)
        fprintf( stderr, " in=%04x out=%04x err=%04x",
                 info->data->hstdin, info->data->hstdout, info->data->hstderr );
    fputc( '\n', stderr );
}

static struct object *startup_info_get_sync( struct object *obj )
{
    struct startup_info *info = (struct startup_info *)obj;
    assert( obj->ops == &startup_info_ops );
    return grab_object( info->sync );
}

/* get a process from an id (and increment the refcount) */
struct process *get_process_from_id( process_id_t id )
{
    struct object *obj = get_ptid_entry( id );

    if (obj && obj->ops == &process_ops) return (struct process *)grab_object( obj );
    set_error( STATUS_INVALID_CID );
    return NULL;
}

/* get a process from a handle (and increment the refcount) */
struct process *get_process_from_handle( obj_handle_t handle, unsigned int access )
{
    struct process *process = (struct process *)get_handle_obj( current->process, handle, access, &process_ops );

    /* WineExplorer X3: a session's process opened by session 0 serves only its own requests (M3) */
    if (!process && get_error() == STATUS_OBJECT_TYPE_MISMATCH && x_is_remote_process_handle( handle ))
        /* B216 step 2: a launch's stand-in (waits and limited queries only, section 6) refuses the rest */
        set_error( x_is_launch_process_handle( handle ) ? STATUS_ACCESS_DENIED : STATUS_NOT_SUPPORTED );
    return process;
}

/* terminate a process with the given exit code */
static void terminate_process( struct process *process, struct thread *skip, int exit_code )
{
    struct thread *thread;

    grab_object( process );  /* make sure it doesn't get freed when threads die */
    process->is_terminating = 1;

restart:
    LIST_FOR_EACH_ENTRY( thread, &process->thread_list, struct thread, proc_entry )
    {
        if (exit_code) thread->exit_code = exit_code;
        if (thread == skip) continue;
        if (thread->state == TERMINATED) continue;
        kill_thread( thread, 1 );
        goto restart;
    }
    release_object( process );
}

/* kill all processes */
static void kill_all_processes(void)
{
    struct list *ptr;

    while ((ptr = list_head( &process_list )))
    {
        struct process *process = LIST_ENTRY( ptr, struct process, entry );
        terminate_process( process, NULL, 1 );
    }
}

/* kill all processes being attached to a console renderer */
void kill_console_processes( struct thread *renderer, int exit_code )
{
    for (;;)  /* restart from the beginning of the list every time */
    {
        struct process *process;

        /* find the first process being attached to 'renderer' and still running */
        LIST_FOR_EACH_ENTRY( process, &process_list, struct process, entry )
        {
            if (process == renderer->process) continue;
            if (process->console && console_get_renderer( process->console ) == renderer) break;
        }
        if (&process->entry == &process_list) break;  /* no process found */
        terminate_process( process, NULL, exit_code );
    }
}

/* a process has been killed (i.e. its last thread died) */
static void process_killed( struct process *process )
{
    assert( list_empty( &process->thread_list ));
    process->end_time = current_time;
    usd_sender_gone( process );  /* B244: the next parentless process may set the user shared data */
    wex_dialog_unprotect( process );
    winstation_process_killed( process );
    close_process_desktop( process );
    process->winstation = 0;
    process->desktop = 0;
    cancel_terminating_process_asyncs( process );
    close_process_handles( process );
    if (process->idle_event) release_object( process->idle_event );
    process->idle_event = NULL;
    assert( !process->console );

    destroy_process_classes( process );
    free_mapped_views( process );
    free_process_user_handles( process );
    remove_process_locks( process );
    set_process_startup_state( process, STARTUP_ABORTED );
    finish_process_tracing( process );
    release_job_process( process );
    start_sigkill_timer( process );
    signal_sync( process->sync );
    x_process_ended( process );  /* WineExplorer X3: session 0's holders get their death notice */
}

/* add a thread to a process running threads list */
void add_process_thread( struct process *process, struct thread *thread )
{
    list_add_tail( &process->thread_list, &thread->proc_entry );
    if (!thread->is_system) process->user_threads++;
    if (!process->running_threads++)
    {
        list_add_tail( &process_list, &process->entry );
        running_processes++;
        if (!process->is_system)
        {
            if (!user_processes++ && shutdown_timeout)
            {
                remove_timeout_user( shutdown_timeout );
                shutdown_timeout = NULL;
            }
        }
    }
    grab_object( thread );
}

/* remove a thread from a process running threads list */
void remove_process_thread( struct process *process, struct thread *thread )
{
    assert( process->running_threads > 0 );
    assert( !list_empty( &process->thread_list ));

    list_remove( &thread->proc_entry );
    if (!thread->is_system) process->user_threads--;

    if (!--process->running_threads)
    {
        /* we have removed the last running thread, exit the process */
        process->exit_code = thread->exit_code;
        generate_debug_event( thread, DbgExitProcessStateChange, process );
        list_remove( &process->entry );
        process_killed( process );
    }
    else if (!thread->is_system) generate_debug_event( thread, DbgExitThreadStateChange, thread );

    release_object( thread );
}

/* suspend all the threads of a process */
void suspend_process( struct process *process )
{
    if (!process->suspend++)
    {
        struct list *ptr, *next;

        LIST_FOR_EACH_SAFE( ptr, next, &process->thread_list )
        {
            struct thread *thread = LIST_ENTRY( ptr, struct thread, proc_entry );
            if (!thread->bypass_proc_suspend && !thread->suspend) stop_thread( thread );
        }
    }
}

/* resume all the threads of a process */
void resume_process( struct process *process )
{
    assert (process->suspend > 0);
    if (!--process->suspend)
    {
        struct list *ptr, *next;

        LIST_FOR_EACH_SAFE( ptr, next, &process->thread_list )
        {
            struct thread *thread = LIST_ENTRY( ptr, struct thread, proc_entry );
            if (!thread->bypass_proc_suspend && !thread->suspend) wake_thread( thread );
        }
    }
}

/* kill a process on the spot */
void kill_process( struct process *process, int violent_death )
{
    if (!violent_death && process->msg_fd)  /* normal termination on pipe close */
    {
        release_object( process->msg_fd );
        process->msg_fd = NULL;
    }

    if (process->sigkill_timeout) return;  /* already waiting for it to die */

    if (violent_death) terminate_process( process, NULL, 1 );
    else
    {
        struct list *ptr;

        grab_object( process );  /* make sure it doesn't get freed when threads die */
        while ((ptr = list_head( &process->thread_list )))
        {
            struct thread *thread = LIST_ENTRY( ptr, struct thread, proc_entry );
            kill_thread( thread, 0 );
        }
        release_object( process );
    }
}

/* detach all processes being debugged by a given thread */
void detach_debugged_processes( struct debug_obj *debug_obj, int exit_code )
{
    for (;;)  /* restart from the beginning of the list every time */
    {
        struct process *process;

        /* find the first process being debugged by 'debugger' and still running */
        LIST_FOR_EACH_ENTRY( process, &process_list, struct process, entry )
            if (process->debug_obj == debug_obj) break;

        if (&process->entry == &process_list) break;  /* no process found */
        if (exit_code)
        {
            process->debug_obj = NULL;
            terminate_process( process, NULL, exit_code );
        }
        else debugger_detach( process, debug_obj );
    }
}


void enum_processes( int (*cb)(struct process*, void*), void *user )
{
    struct list *ptr, *next;

    LIST_FOR_EACH_SAFE( ptr, next, &process_list )
    {
        struct process *process = LIST_ENTRY( ptr, struct process, entry );
        if ((cb)(process, user)) break;
    }
}

/* GPL-2.0-or-later S14b. running_threads counts live thread objects, including
 * suspended ones, not runnable threads. Accept exactly one initialized live
 * initial thread, created suspended and never resumed (sticky bit in thread.c).
 * Wine's native loader necessarily executes before init_process_done; the rule
 * protects the Windows entry point, not that bootstrap. No parent-PID rule:
 * S18 deliberately uses the retained caller as the child's designated parent. */
unsigned int process_e1s_profile_committable( struct process *process )
{
    struct process *p;
    struct thread *thread;
    int found = 0;
    LIST_FOR_EACH_ENTRY( p, &e1s_profile_processes, struct process, e1s_profile_entry )
        if (p == process) { found = 1; break; }
    if (!found) return STATUS_INVALID_CID;
    if (process->e1s_profile_dead || process->is_terminating || !process->running_threads ||
        process->startup_state == STARTUP_ABORTED) return STATUS_PROCESS_IS_TERMINATING;
    if (memcmp( process->e1s_profile_lease_id, (unsigned char[16]){0}, 16 )) return STATUS_RESOURCE_IN_USE;
    if (!process->e1s_profile_unstarted || process->startup_state != STARTUP_DONE ||
        process->running_threads != 1 || list_empty( &process->thread_list )) return STATUS_INVALID_DEVICE_STATE;
    thread = LIST_ENTRY( list_head( &process->thread_list ), struct thread, proc_entry );
    if (list_next( &process->thread_list, &thread->proc_entry ) || thread->state == TERMINATED ||
        !thread->suspend) return STATUS_INVALID_DEVICE_STATE;
    return STATUS_SUCCESS;
}

/* Object refcounts include broker token handles and dead process handles and
 * cannot count profile users. Scan committed identities plus pending/live
 * primary and thread impersonation tokens, including descendants and pending
 * native termination. */
int process_e1s_profile_busy( const struct sid *sid )
{
    static const unsigned char nt_authority[6] = SECURITY_NT_AUTHORITY;
    struct process *process;
    struct thread *thread;
    LIST_FOR_EACH_ENTRY( process, &e1s_profile_processes, struct process, e1s_profile_entry )
    {
        if (process->e1s_profile_dead) continue;
        if (memcmp( process->e1s_profile_lease_id, (unsigned char[16]){0}, 16 ) &&
            sid->revision == SID_REVISION && sid->sub_count == 5 &&
            !memcmp( &sid->id_auth, &nt_authority, sizeof(sid->id_auth) ) &&
            !memcmp( sid->sub_auth, process->e1s_profile_sid, sizeof(process->e1s_profile_sid) )) return 1;
        if (!process->token || equal_sid( token_get_user_sid( process->token ), sid )) return 1;
        LIST_FOR_EACH_ENTRY( thread, &process->thread_list, struct thread, proc_entry )
            if (thread->token && equal_sid( token_get_user_sid( thread->token ), sid )) return 1;
    }
    return 0;
}

/* set the debugged flag in the process PEB */
int set_process_debug_flag( struct process *process, int flag )
{
    char data = (flag != 0);
    client_ptr_t peb32 = 0;

    if (is_wow64_process( process )) peb32 = process->peb + 0x1000;

    /* BeingDebugged flag is the byte at offset 2 in the PEB */
    if (peb32 && !write_process_memory( process, peb32 + 2, 1, &data, NULL )) return 0;
    return write_process_memory( process, process->peb + 2, 1, &data, NULL );
}

/* create a new process */
DECL_HANDLER(new_process)
{
    struct startup_info *info;
    const void *info_ptr;
    struct unicode_str desktop_path = {0};
    struct object_params params;
    struct process *process = NULL;
    struct token *token = NULL;
    struct debug_obj *debug_obj = NULL;
    struct process *parent;
    struct thread *parent_thread = current;
    int socket_fd = thread_get_inflight_fd( current, req->socket_fd );
    const obj_handle_t *handles = NULL;
    const obj_handle_t *job_handles = NULL;
    unsigned int i, job_handle_count, status;
    struct job *job;
    int isolate = 0, dialog = 0, pp_job_check;
    struct object *dialog_objs[4] = { NULL };
    char *wex_env = NULL;
    data_size_t wex_env_size = 0;
    unsigned char protection = 0;

    if (socket_fd == -1)
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }
    if (!get_req_object_attributes( &params ))
    {
        set_error( STATUS_INVALID_PARAMETER );
        close( socket_fd );
        return;
    }
    if (params.root) release_object( params.root );  /* unused */

    if (fcntl( socket_fd, F_SETFL, O_NONBLOCK ) == -1)
    {
        set_error( STATUS_INVALID_HANDLE );
        close( socket_fd );
        return;
    }
    if (shutdown_stage)
    {
        set_error( STATUS_SHUTDOWN_IN_PROGRESS );
        close( socket_fd );
        return;
    }

    if (req->parent_process)
    {
        if (!(parent = get_process_from_handle( req->parent_process, PROCESS_CREATE_PROCESS)))
        {
            close( socket_fd );
            return;
        }
        parent_thread = NULL;
    }
    else parent = (struct process *)grab_object( current->process );

    /* WineExplorer elevation: when the verified broker creates a process for an explicit token
     * with the caller as designated parent, the parent supplies placement only. The caller's
     * job and debugger are not inherited, so the caller cannot suspend, stall or kill the
     * elevated process through them. Inputs that would bring them back are refused. */
    if (req->parent_process && req->token && sysrun_process_is_broker( current->process ))
    {
        /* the broker launches on its own identity: never from an impersonating thread */
        if (current->token || req->debug || req->jobs_size || (req->flags & PROCESS_CREATE_FLAGS_INHERIT_HANDLES))
        {
            set_error( STATUS_ACCESS_DENIED );
            close( socket_fd );
            release_object( parent );
            return;
        }
        isolate = 1;
    }

    /* E1-S18e R8: a credentials dialog of the verified broker (the broker's own token, no designated
     * parent, exactly two listed handles: the dialog's pipe ends) is protected from creation. The
     * shipping click-consent window passes no handle list and is not affected. */
    if (!req->parent_process && !req->token && req->handles_size == 2 * sizeof(obj_handle_t) &&
        sysrun_process_is_broker( current->process ))
        dialog = 1;

    /* If a job further in the job chain does not permit breakaway process creation
     * succeeds and the process which is trying to breakaway is assigned to that job. */
    if (!isolate && parent->job && (req->flags & PROCESS_CREATE_FLAGS_BREAKAWAY) &&
        !(parent->job->limit_flags & (JOB_OBJECT_LIMIT_BREAKAWAY_OK | JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK)))
    {
        set_error( STATUS_ACCESS_DENIED );
        close( socket_fd );
        release_object( parent );
        return;
    }

    /* B238: the protection is decided here, from the creating process (never an attribute-named parent) and the
     * raw request; the client decides nothing (docs/PROTECTED_PROCESSES.md, section 1). After the breakaway
     * refusal: in a job without breakaway, CREATE_BREAKAWAY_FROM_JOB with a protection level fails with 5, not 577
     * (measured on Windows 11) */
    if ((status = protection_for_new_process( current->process, req->flags, req->protection, &protection )))
    {
        set_error( status );
        close( socket_fd );
        release_object( parent );
        return;
    }

    /* build the startup info for a new process */
    if (!(info = alloc_object( &startup_info_ops )))
    {
        close( socket_fd );
        release_object( parent );
        return;
    }
    info->sync     = NULL;
    info->process  = NULL;
    info->data     = NULL;

    if (!(info->sync = create_internal_sync( 1, 0 )))
    {
        close( socket_fd );
        goto done;
    }

    info_ptr = get_req_data_after_objattr( &params, &info->data_size );

    if ((req->handles_size & 3) || req->handles_size > info->data_size)
    {
        set_error( STATUS_INVALID_PARAMETER );
        close( socket_fd );
        goto done;
    }
    if (req->handles_size)
    {
        handles = info_ptr;
        info_ptr = (const char *)info_ptr + req->handles_size;
        info->data_size -= req->handles_size;
    }

    if ((req->jobs_size & 3) || req->jobs_size > info->data_size)
    {
        set_error( STATUS_INVALID_PARAMETER );
        close( socket_fd );
        goto done;
    }
    if (req->jobs_size)
    {
        job_handles = info_ptr;
        info_ptr = (const char *)info_ptr + req->jobs_size;
        info->data_size -= req->jobs_size;
    }

    job_handle_count = req->jobs_size / sizeof(*handles);
    for (i = 0; i < job_handle_count; ++i)
    {
        if (!(job = get_job_obj( current->process, job_handles[i], JOB_OBJECT_ASSIGN_PROCESS )))
        {
            close( socket_fd );
            goto done;
        }
        release_object( job );
    }

    info->info_size = min( req->info_size, info->data_size );

    if (req->info_size < sizeof(*info->data))
    {
        /* make sure we have a full startup_info_data structure */
        data_size_t env_size = info->data_size - info->info_size;
        data_size_t info_size = min( req->info_size, offsetof( struct startup_info_data, curdir_len ));

        if (!(info->data = mem_alloc( sizeof(*info->data) + env_size )))
        {
            close( socket_fd );
            goto done;
        }
        memcpy( info->data, info_ptr, info_size );
        memset( (char *)info->data + info_size, 0, sizeof(*info->data) - info_size );
        memcpy( info->data + 1, (const char *)info_ptr + req->info_size, env_size );
        info->info_size = sizeof(struct startup_info_data);
        info->data_size = info->info_size + env_size;
    }
    else
    {
        data_size_t pos = sizeof(*info->data);

        if (!(info->data = memdup( info_ptr, info->data_size )))
        {
            close( socket_fd );
            goto done;
        }
#define FIXUP_LEN(len) do { (len) = min( (len), info->info_size - pos ); pos += (len); } while(0)
        FIXUP_LEN( info->data->imagepath_len );
        FIXUP_LEN( info->data->curdir_len );
        FIXUP_LEN( info->data->dllpath_len );
        FIXUP_LEN( info->data->cmdline_len );
        FIXUP_LEN( info->data->title_len );
        desktop_path.str = (WCHAR *)((char *)info->data + pos);
        FIXUP_LEN( info->data->desktop_len );
        desktop_path.len = info->data->desktop_len;
        FIXUP_LEN( info->data->shellinfo_len );
        FIXUP_LEN( info->data->runtime_len );
#undef FIXUP_LEN
    }

    if (req->token && !(token = get_token_obj( current->process, req->token, TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY )))
    {
        close( socket_fd );
        goto done;
    }
    /* WineExplorer B216 step 2 (docs/SESSION0_USER_LAUNCH.md): session 0's token for a linked session's user makes
     * this a launch in that session, not a process here; its own checks (C4) replace the stock one below */
    if (token && session0_server && token_launch_session( token ))
    {
        close( socket_fd );
        if (req->debug) set_error( STATUS_ACCESS_DENIED );
        else if (wex_launch_handles_refused( info->data, req->handles_size ))
            set_error( STATUS_NOT_SUPPORTED );  /* N1: no handle crosses servers; refused, not dropped */
        else if (!token_launch_unchanged( token ))
            set_error( STATUS_ACCESS_DENIED );  /* N2: a restricted or adjusted copy; its restrictions would be lost */
        else x_launch_start( token, token_launch_session( token ), info->data, req->wex_launch, req->wex_file_id,
                             req->wex_file_size, req->wex_file_dev, &reply->handle );
        goto done;
    }
    /* WineExplorer B216 step 2: the session's launcher starts a queued launch; its child gets the session's view (the
     * user server's prefix and Unix variables), checked and given by this server only */
    if ((req->wex_launch & WEX_LAUNCH_SESSION_CHILD) &&
        !(wex_env_size = x_launch_child_env( req->wex_launch_id, req->wex_file_id, req->wex_file_dev,
                                             req->wex_file_size, &wex_env )))
    {
        close( socket_fd );
        goto done;
    }
    if (token && (status = token_check_assign_primary( token )))
    {
        close( socket_fd );
        set_error( status );
        goto done;
    }
    if (req->debug && !(debug_obj = get_debug_obj( current->process, req->debug, DEBUG_PROCESS_ASSIGN )))
    {
        close( socket_fd );
        goto done;
    }
    /* B238: an explicit debugger is attached to a protected process only if both the creator and the process that
     * debugs through the debug object dominate it, as debug_process requires; otherwise the creation fails with 5
     * (section 2, "Debugging") */
    if (debug_obj && protection &&
        (!protection_dominates( current->process->protection, protection ) ||
         !protection_dominates( debug_obj_protection( debug_obj ), protection )))
    {
        set_error( STATUS_ACCESS_DENIED );
        close( socket_fd );
        goto done;
    }
    if (dialog && (req->debug || !wex_dialog_pipes_valid( current->process, handles, dialog_objs ) ||
                   !wex_dialog_pass_credentials( socket_fd )))
    {
        set_error( STATUS_ACCESS_DENIED );
        close( socket_fd );
        goto done;
    }
#ifdef WEX_E1S6_TRANSPORT_TEST
    if (!dialog && sysrun_active) wex_dialog_pass_credentials( socket_fd );
#endif

    if (!(process = create_process( socket_fd, parent, req->flags, info->data, params.sd,
                                    handles, req->handles_size / sizeof(*handles), token )))
        goto done;
    /* B245: its creator may create its initial thread whatever access it asked for on the process handle, as
     * NtCreateUserProcess does on Windows; anyone else needs PROCESS_CREATE_THREAD (new_thread) */
    process->initial_creator = (struct process *)grab_object( current->process );
    /* B369: the Windows kernel maps the image and ntdll for the creator; Wine's loader opens them in the new process
     * before it has started, and open_fd judges those opens as this token's (confined_startup_open) */
    process->startup_token = (struct token *)grab_object( current->token ? current->token : current->process->token );
    process->startup_creator = (struct process *)grab_object( current->process );

    if (dialog)
    {
        /* protected before the reply: nothing else can reach the dialog, its threads or its pipes */
        process->wex_creator = (struct process *)grab_object( current->process );
        memcpy( process->wex_protected, dialog_objs, sizeof(dialog_objs) );
        memset( dialog_objs, 0, sizeof(dialog_objs) );
        list_add_tail( &wex_dialogs, &process->wex_dialog_entry );
#ifdef WEX_R8_SERVER_TEST
        fprintf( stderr, "wex-r8: dialog %04x protected\n", process->id );
#endif
    }

    if (protection)
    {
        process->protection = protection;
        process->pp_creator = (struct process *)grab_object( current->process );
    }
    /* B238: inherited handles to protected processes and threads get what this process may hold on them */
    if (req->flags & PROCESS_CREATE_FLAGS_INHERIT_HANDLES) narrow_inherited_handles( process );

    process->machine = req->machine;
    process->startup_info = (struct startup_info *)grab_object( info );

    /* keep the command line for ProcessCommandLineInformation: the startup data is freed once the process runs,
     * and reading it from the process's memory needs more access than a limited query has */
    if (info->data->cmdline_len)
    {
        const char *str = (const char *)(info->data + 1) + info->data->imagepath_len + info->data->curdir_len +
                          info->data->dllpath_len;
        if ((process->cmdline = memdup( str, info->data->cmdline_len )))
            process->cmdlinelen = info->data->cmdline_len;
    }

    /* B238: job membership at creation does not depend on protection: an explicit job list and an inherited job
     * that would keep the process are joined whatever the creator may hold on the new process (BWO-8; the
     * creator's own job assignment later, by handle, is limited by the creation clamp instead). The one refusal,
     * inferred (the exact Windows condition is unconfirmed): a protected creator that does not dominate the new
     * protected process may not place it in a job, judged as an open by that creator for
     * PROCESS_SET_QUOTA | PROCESS_TERMINATE; it fails with 5. Where breakaway lets the process leave the chain
     * anyway, nothing is joined. */
    pp_job_check = protection && current->process->protection;
    if (pp_job_check && job_handle_count &&
        !protection_permits( &process->obj, PROCESS_SET_QUOTA | PROCESS_TERMINATE, current->process ))
        goto done;
    job = isolate ? NULL : parent->job;
    while (job)
    {
        if (!(job->limit_flags & JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK)
                && !(req->flags & PROCESS_CREATE_FLAGS_BREAKAWAY
                && job->limit_flags & JOB_OBJECT_LIMIT_BREAKAWAY_OK))
            break;
        job = job->parent;
    }
    if (job)
    {
        if (pp_job_check &&
            !protection_permits( &process->obj, PROCESS_SET_QUOTA | PROCESS_TERMINATE, current->process ))
            goto done;
        add_job_process( job, process );
        assert( !get_error() );
    }

    for (i = 0; i < job_handle_count; ++i)
    {
        job = get_job_obj( current->process, job_handles[i], JOB_OBJECT_ASSIGN_PROCESS );
        add_job_process( job, process );
        release_object( job );
        if (get_error())
        {
            release_job_process( process );
            goto done;
        }
    }

    /* connect to the window station */
    connect_process_winstation( process, desktop_path, parent_thread, parent );

    /* inherit the process console, but keep pseudo handles (< 0), and 0 (= not attached to a console) as is */
    if ((int)info->data->console > 0)
        info->data->console = duplicate_handle( parent, info->data->console, process,
                                                0, 0, DUPLICATE_SAME_ACCESS );

    /* an isolated elevation gets no standard handles from the caller (the broker passes none) */
    if (isolate)
        info->data->hstdin = info->data->hstdout = info->data->hstderr = 0;
    else if (!(req->flags & PROCESS_CREATE_FLAGS_INHERIT_HANDLES) && info->data->console != 1)
    {
        info->data->hstdin  = duplicate_handle( parent, info->data->hstdin, process,
                                                0, 0, DUPLICATE_SAME_ACCESS | DUPLICATE_SAME_ATTRIBUTES );
        info->data->hstdout = duplicate_handle( parent, info->data->hstdout, process,
                                                0, 0, DUPLICATE_SAME_ACCESS | DUPLICATE_SAME_ATTRIBUTES );
        info->data->hstderr = duplicate_handle( parent, info->data->hstderr, process,
                                                0, 0, DUPLICATE_SAME_ACCESS | DUPLICATE_SAME_ATTRIBUTES );
        /* some handles above may have been invalid; this is not an error */
        if (get_error() == STATUS_INVALID_HANDLE ||
            get_error() == STATUS_OBJECT_TYPE_MISMATCH) clear_error();
    }

    /* attach to the debugger */
    if (debug_obj)
    {
        process->debug_obj = debug_obj;
        process->debug_children = !(req->flags & PROCESS_CREATE_FLAGS_NO_DEBUG_INHERIT);
    }
    else if (!isolate && parent->debug_children &&
             (!protection || protection_dominates( debug_obj_protection( parent->debug_obj ), protection )))
    {
        /* B238: an inherited debugger that does not dominate a protected child is not attached to it; the parent
         * stays debugged and the child runs undebugged (section 2, "Debugging") */
        process->debug_obj = parent->debug_obj;
        /* debug_children is set to 1 by default */
    }

    if (info->data->process_group_id == parent->group_id)
        process->group_id = parent->group_id;
    else
        info->data->process_group_id = process->group_id;

    info->process = (struct process *)grab_object( process );
    reply->info = alloc_handle( current->process, info, SYNCHRONIZE, 0 );
    reply->pid = get_process_id( process );
    /* B238: the creator of a protected process gets the allowed set plus PROCESS_TERMINATE, within the creation mask */
    reply->handle = alloc_handle_no_access_check( current->process, process,
                                                  protection_creator_access( &process->obj, req->access,
                                                                             current->process ),
                                                  params.attr );
    /* decided on the new process's own token, after the inheritance or the conversion of an impersonation token */
    reply->keep_group = token_keeps_system_group( process->token );
    if (wex_env && reply->handle)
    {
        /* R3: the child is its launch's, the only one (x_launch_child_env refused a second); R1: it fits (checked) */
        x_launch_child_created( req->wex_launch_id, process );
        set_reply_data_ptr( wex_env, wex_env_size );
        wex_env = NULL;
    }

 done:
    free( wex_env );
    for (i = 0; i < ARRAY_SIZE(dialog_objs); i++) if (dialog_objs[i]) release_object( dialog_objs[i] );
    if (process) release_object( process );
    if (debug_obj) release_object( debug_obj );
    if (token) release_object( token );
    release_object( parent );
    release_object( info );
}

/* Retrieve information about a newly started process */
DECL_HANDLER(get_new_process_info)
{
    struct startup_info *info;

    if ((info = (struct startup_info *)get_handle_obj( current->process, req->info,
                                                       0, &startup_info_ops )))
    {
        reply->success = is_process_init_done( info->process );
        reply->exit_code = info->process->exit_code;
        release_object( info );
    }
}

/* Itererate processes using global process list */
DECL_HANDLER(get_next_process)
{
    struct process *process;
    struct list *ptr;

    if (req->flags > 1)
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }

    if (!req->last)
    {
        ptr = req->flags ? list_tail( &process_list ) : list_head( &process_list );
    }
    else
    {
        if (!(process = get_process_from_handle( req->last, 0 ))) return;
        ptr = req->flags ? list_prev( &process_list, &process->entry )
                         : list_next( &process_list, &process->entry );
        release_object( process );
    }

    while (ptr)
    {
        process = LIST_ENTRY( ptr, struct process, entry );
        if ((reply->handle = alloc_handle( current->process, process, req->access, req->attributes )))
        {
            process_startup_handle_given( &process->obj, current->process,
                                          get_handle_access( current->process, reply->handle ));
            return;
        }
        ptr = req->flags ? list_prev( &process_list, &process->entry )
                         : list_next( &process_list, &process->entry );
    }
    set_error( STATUS_NO_MORE_ENTRIES );
}

/* Retrieve the new process startup info */
DECL_HANDLER(get_startup_info)
{
    struct process *process = current->process;
    struct startup_info *info = process->startup_info;
    data_size_t size;

    if (!info) return;

    /* we return the data directly without making a copy so this can only be called once */
    reply->debugged = !!process->debug_obj;
    reply->machine = process->machine;
    reply->info_size = info->info_size;
    size = info->data_size;
    if (size > get_reply_max_size()) size = get_reply_max_size();
    set_reply_data_ptr( info->data, size );
    info->data = NULL;
    info->data_size = 0;
}

/* signal the end of the process initialization */
DECL_HANDLER(init_process_done)
{
    struct process *process = current->process;

    if (is_process_init_done(process))
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }

    /* a package context is kept only by a process started from the executable of the application */
    if (token_package_pending( process->token ))
    {
        set_error( STATUS_ACCESS_DENIED );
        return;
    }

    current->teb = req->teb;
    process->peb = req->peb;

    process->start_time = current_time;

    init_process_tracing( process );
    generate_startup_debug_events( process );
    set_process_startup_state( process, STARTUP_DONE );

    if (process->image_info.subsystem != IMAGE_SUBSYSTEM_WINDOWS_CUI)
        process->idle_event = create_event( NULL, empty_str, 0, 1, 0, NULL );
    if (process->debug_obj) set_process_debug_flag( process, 1 );
    reply->suspend = (current->suspend || process->suspend);
}

/* open a handle to a process */
DECL_HANDLER(open_process)
{
    struct process *process;

    reply->handle = 0;
    /* WineExplorer X3: in session 0, a session's process is opened from its server (STATUS_PENDING: the handle is
     * the call, which ntdll waits on before x_process_result) */
    if (x_open_remote_process( req->pid, req->access, req->attributes, &reply->handle )) return;
    process = get_process_from_id( req->pid );
    if (process)
    {
        reply->handle = alloc_handle( current->process, process, req->access, req->attributes );
        if (reply->handle)
            process_startup_handle_given( &process->obj, current->process,
                                          get_handle_access( current->process, reply->handle ));
        release_object( process );
    }
}

/* terminate a process */
DECL_HANDLER(terminate_process)
{
    int exit_code = req->exit_code;
    struct process *process;

    if (req->handle)
    {
        process = get_process_from_handle( req->handle, PROCESS_TERMINATE );
        if (!process) return;
    }
    else
    {
        process = (struct process *)grab_object( current->process );
        if (process->is_terminating) exit_code = 0; /* use stored exit code */
    }

    terminate_process( process, current, exit_code );
    reply->self = (current->process == process);
    if (reply->self) reply->exit_code = current->exit_code;
    release_object( process );
}

/* fetch information about a process */
DECL_HANDLER(get_process_info)
{
    struct process *process;
    struct x_rproc *rproc;
    int remote;

    /* WineExplorer X3: a session's process opened by session 0, from its owner's information */
    if ((rproc = x_remote_process_from_handle( req->handle, PROCESS_QUERY_LIMITED_INFORMATION, &remote )))
    {
        x_remote_process_info( rproc, reply );
        release_object( rproc );
        return;
    }
    if (remote) return;
    if ((process = get_process_from_handle( req->handle, PROCESS_QUERY_LIMITED_INFORMATION )))
    {
        reply->pid              = get_process_id( process );
        reply->ppid             = process->parent_id;
        reply->exit_code        = process->exit_code;
        reply->priority         = process->priority;
        reply->base_priority    = process->base_priority;
        reply->disable_boost    = process->disable_boost;
        reply->affinity         = process->affinity;
        reply->peb              = process->peb;
        reply->start_time       = process->start_time;
        reply->end_time         = process->end_time;
        reply->protection       = process->protection;
        reply->session_id       = process->session_id;
        reply->machine          = process->machine;
        if (get_reply_max_size())
        {
            if (!process->running_threads) set_error( STATUS_PROCESS_IS_TERMINATING );
            else set_reply_data( &process->image_info, min( sizeof(process->image_info), get_reply_max_size() ));
        }
        release_object( process );
    }
}

/* retrieve debug information about a process */
DECL_HANDLER(get_process_debug_info)
{
    struct process *process;

    /* ProcessDebugObjectHandle, ProcessDebugPort and ProcessDebugFlags need PROCESS_QUERY_INFORMATION on Windows,
     * not the limited right (B238, section 2: a non-dominating caller gets no debug object of a protected process) */
    if (!(process = get_process_from_handle( req->handle, PROCESS_QUERY_INFORMATION ))) return;

    reply->debug_children = process->debug_children;
    if (!process->debug_obj) set_error( STATUS_PORT_NOT_SET );
    else reply->debug = alloc_handle( current->process, process->debug_obj, MAXIMUM_ALLOWED, 0 );
    release_object( process );
}

/* the command line a process was given (ProcessCommandLineInformation), with the limited query right as on Windows;
 * for a process started without startup data (from Unix) it is read from its PEB */
DECL_HANDLER(get_process_command_line)
{
    struct process *process;
    WCHAR *buffer = NULL;
    data_size_t len = 0;

    if (!(process = get_process_from_handle( req->handle, PROCESS_QUERY_LIMITED_INFORMATION ))) return;

    if (process->cmdline) len = process->cmdlinelen;
    else if (process->peb && process->running_threads)
    {
        ULONG64 params;
        UNICODE_STRING64 str;

        if (read_process_memory( process, process->peb + offsetof( PEB64, ProcessParameters ), sizeof(params),
                                 (char *)&params ) &&
            read_process_memory( process, params + offsetof( RTL_USER_PROCESS_PARAMETERS64, CommandLine ),
                                 sizeof(str), (char *)&str ) &&
            (!str.Length || ((buffer = mem_alloc( str.Length )) &&
                             read_process_memory( process, str.Buffer, str.Length, (char *)buffer ))))
            len = str.Length;
        else
        {
            free( buffer );
            release_object( process );
            return;  /* the read set the error */
        }
    }
    reply->len = len;
    if (len > get_reply_max_size()) set_error( STATUS_BUFFER_TOO_SMALL );
    else if (len) set_reply_data( buffer ? buffer : process->cmdline, len );
    free( buffer );
    release_object( process );
}

/* fetch the name of the process image */
DECL_HANDLER(get_process_image_name)
{
    struct process *process = NULL;
    struct x_rproc *rproc = NULL;
    const WCHAR *image;
    data_size_t len = 0;
    int remote = 0;

    /* WineExplorer X3: a session's process opened by session 0 gives its owner's image name */
    if (!req->pid) rproc = x_remote_process_from_handle( req->handle, PROCESS_QUERY_LIMITED_INFORMATION, &remote );
    if (rproc) image = x_remote_process_image( rproc, &len );
    else
    {
        if (remote) return;
        if (req->pid) process = get_process_from_id( req->pid );
        else          process = get_process_from_handle( req->handle, PROCESS_QUERY_LIMITED_INFORMATION );

        if (!process) return;
        image = process->image;
        len = process->imagelen;
        if (!image) set_error( STATUS_INVALID_HANDLE );
    }
    if (image)
    {
        struct unicode_str name = { image, len };
        /* skip the \??\ prefix */
        if (req->win32 && name.len > 6 * sizeof(WCHAR) && name.str[5] == ':')
        {
            name.str += 4;
            name.len -= 4 * sizeof(WCHAR);
        }
        /* FIXME: else resolve symlinks in NT path */

        reply->len = name.len;
        if (name.len <= get_reply_max_size())
        {
            WCHAR *ptr = set_reply_data( name.str, name.len );
            /* change \??\ to \\?\ */
            if (req->win32 && name.len > sizeof(WCHAR) && ptr[1] == '?') ptr[1] = '\\';
        }
        else set_error( STATUS_BUFFER_TOO_SMALL );
    }
    if (process) release_object( process );
    if (rproc) release_object( rproc );
}

/* retrieve information about a process memory usage */
DECL_HANDLER(get_process_vm_counters)
{
    struct process *process = get_process_from_handle( req->handle, PROCESS_QUERY_LIMITED_INFORMATION );

    if (!process) return;
    if (process->unix_pid != -1)
    {
#ifdef linux
        FILE *f;
        char proc_path[32], line[256];
        unsigned long value;

        snprintf( proc_path, sizeof(proc_path), "/proc/%u/status", process->unix_pid );
        if ((f = fopen( proc_path, "r" )))
        {
            while (fgets( line, sizeof(line), f ))
            {
                if (sscanf( line, "VmPeak: %lu", &value ))
                    reply->peak_virtual_size = (mem_size_t)value * 1024;
                else if (sscanf( line, "VmSize: %lu", &value ))
                    reply->virtual_size = (mem_size_t)value * 1024;
                else if (sscanf( line, "VmHWM: %lu", &value ))
                    reply->peak_working_set_size = (mem_size_t)value * 1024;
                else if (sscanf( line, "VmRSS: %lu", &value ))
                    reply->working_set_size = (mem_size_t)value * 1024;
                else if (sscanf( line, "RssAnon: %lu", &value ))
                    reply->pagefile_usage += (mem_size_t)value * 1024;
                else if (sscanf( line, "VmSwap: %lu", &value ))
                    reply->pagefile_usage += (mem_size_t)value * 1024;
            }
            reply->peak_pagefile_usage = reply->pagefile_usage;
            fclose( f );
        }
        else set_error( STATUS_ACCESS_DENIED );
#elif defined(HAVE_LIBPROCSTAT)
        struct procstat *procstat;
        unsigned int count;

        if ((procstat = procstat_open_sysctl()))
        {
            struct kinfo_proc *kp = procstat_getprocs( procstat, KERN_PROC_PID, process->unix_pid, &count );
            if (kp)
            {
                reply->virtual_size = kp->ki_size;
                reply->peak_virtual_size = reply->virtual_size;
                reply->working_set_size = kp->ki_rssize << PAGE_SHIFT;
                reply->peak_working_set_size = kp->ki_rusage.ru_maxrss * 1024;
                procstat_freeprocs( procstat, kp );
            }
            else set_error( STATUS_ACCESS_DENIED );
            procstat_close( procstat );
        }
        else set_error( STATUS_ACCESS_DENIED );
#endif
    }
    else set_error( STATUS_ACCESS_DENIED );
    release_object( process );
}

/* Retrieve a process's I/O counters; zero where the host does not say (as before this request existed) */
DECL_HANDLER(get_process_io_counters)
{
    struct process *process = get_process_from_handle( req->handle, PROCESS_QUERY_LIMITED_INFORMATION );

    if (!process) return;
#ifdef linux
    if (process->unix_pid != -1)
    {
        FILE *f;
        char proc_path[32], line[256];
        unsigned long long value;

        snprintf( proc_path, sizeof(proc_path), "/proc/%u/io", process->unix_pid );
        if ((f = fopen( proc_path, "r" )))
        {
            /* rchar/wchar count the bytes of every read and write call, syscr/syscw the calls */
            while (fgets( line, sizeof(line), f ))
            {
                if (sscanf( line, "rchar: %llu", &value )) reply->read_bytes = value;
                else if (sscanf( line, "wchar: %llu", &value )) reply->write_bytes = value;
                else if (sscanf( line, "syscr: %llu", &value )) reply->read_operations = value;
                else if (sscanf( line, "syscw: %llu", &value )) reply->write_operations = value;
            }
            fclose( f );
        }
    }
#endif
    release_object( process );
}

void set_process_base_priority( struct process *process, int base_priority )
{
    struct thread *thread;

    if (base_priority < LOW_PRIORITY + 1 || base_priority > HIGH_PRIORITY)
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }

    process->base_priority = base_priority;

    LIST_FOR_EACH_ENTRY( thread, &process->thread_list, struct thread, proc_entry )
    {
        set_thread_base_priority( thread, thread->base_priority );
    }
}

static void set_process_priority( struct process *process, int priority )
{
    int base_priority;

    process->priority = priority;

    switch (priority)
    {
    case PROCESS_PRIOCLASS_IDLE:
        base_priority = 4;
        break;
    case PROCESS_PRIOCLASS_BELOW_NORMAL:
        base_priority = 6;
        break;
    case PROCESS_PRIOCLASS_NORMAL:
        base_priority = 8;
        break;
    case PROCESS_PRIOCLASS_ABOVE_NORMAL:
        base_priority = 10;
        break;
    case PROCESS_PRIOCLASS_HIGH:
        base_priority = 13;
        break;
    case PROCESS_PRIOCLASS_REALTIME:
        base_priority = 24;
        break;
    default:
        base_priority = 8;
    }

    set_process_base_priority( process, base_priority );
}

static void set_process_disable_boost( struct process *process, int disable_boost )
{
    struct thread *thread;

    process->disable_boost = disable_boost;

    LIST_FOR_EACH_ENTRY( thread, &process->thread_list, struct thread, proc_entry )
    {
        set_thread_disable_boost( thread, disable_boost );
    }
}

static void set_process_affinity( struct process *process, affinity_t affinity )
{
    struct thread *thread;

    if (!process->running_threads)
    {
        set_error( STATUS_PROCESS_IS_TERMINATING );
        return;
    }

    process->affinity = affinity;

    LIST_FOR_EACH_ENTRY( thread, &process->thread_list, struct thread, proc_entry )
    {
        set_thread_affinity( thread, affinity );
    }
}

/* set information about a process */
DECL_HANDLER(set_process_info)
{
    struct process *process;

    if ((process = get_process_from_handle( req->handle, PROCESS_SET_INFORMATION )))
    {
        if (req->mask & SET_PROCESS_INFO_PRIORITY) set_process_priority( process, req->priority );
        if (req->mask & SET_PROCESS_INFO_BASE_PRIORITY) set_process_base_priority( process, req->base_priority );
        if (req->mask & SET_PROCESS_INFO_DISABLE_BOOST) set_process_disable_boost( process, req->disable_boost );
        if (req->mask & SET_PROCESS_INFO_AFFINITY) set_process_affinity( process, req->affinity );
        if (req->mask & SET_PROCESS_INFO_TOKEN)
        {
            struct token *token;

            if ((token = get_token_obj( current->process, req->token, TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY )))
            {
                unsigned int status = token_check_assign_primary( token );

                /* a package context is settled by starting a process, not by a new token for a running one */
                if (!status && token_package_pending( token )) status = STATUS_ACCESS_DENIED;
                /* Windows 11 (measured) takes a new token only for a process whose initial thread never ran (created
                 * suspended); a process may still set its own (the loader's elevate_token) */
                if (!status && process != current->process && !process->e1s_profile_unstarted)
                    status = STATUS_NOT_SUPPORTED;
                if (status)
                {
                    set_error( status );
                    release_object( token );
                }
                else if (!e1s_profile_process_started( token )) release_object( token );
                else
                {
                    int kept = token_keeps_system_group( process->token );

                    release_object( process->token );
                    process->token = token;
                    /* a process that loses the system group with its new token loses the raised file access */
                    if (kept && !token_keeps_system_group( token )) process->peer_gid = -1;
                }
            }
        }
        release_object( process );
    }
}

/* read data from a process address space */
DECL_HANDLER(read_process_memory)
{
    struct process *process;
    data_size_t len = get_reply_max_size();

    if (!(process = get_process_from_handle( req->handle, PROCESS_VM_READ ))) return;

    if (len)
    {
        char *buffer = mem_alloc( len );
        if (buffer)
        {
            if (read_process_memory( process, req->addr, len, buffer ))
                set_reply_data_ptr( buffer, len );
            else
                free( buffer );
        }
    }
    release_object( process );
}

/* write data to a process address space */
DECL_HANDLER(write_process_memory)
{
    struct process *process;

    if ((process = get_process_from_handle( req->handle, PROCESS_VM_WRITE )))
    {
        data_size_t len = get_req_data_size();
        reply->written = 0;
        if (len) write_process_memory( process, req->addr, len, get_req_data(), &reply->written );
        release_object( process );
    }
}

/* retrieve the process idle event */
DECL_HANDLER(get_process_idle_event)
{
    struct process *process;

    reply->event = 0;
    if ((process = get_process_from_handle( req->handle, PROCESS_QUERY_INFORMATION )))
    {
        if (process->idle_event)
            reply->event = alloc_handle( current->process, process->idle_event,
                                         EVENT_ALL_ACCESS, 0 );
        release_object( process );
    }
}

/* make the current process a system process */
DECL_HANDLER(make_process_system)
{
    struct process *process;
    struct thread *thread;

    if (!shutdown_event)
    {
        if (!(shutdown_event = create_event( NULL, empty_str, OBJ_PERMANENT, 1, 0, NULL ))) return;
        release_object( shutdown_event );
    }

    if (!(process = get_process_from_handle( req->handle, PROCESS_SET_INFORMATION ))) return;

    if (!(reply->event = alloc_handle( current->process, shutdown_event, SYNCHRONIZE, 0 )))
    {
        release_object( process );
        return;
    }

    if (!process->is_system)
    {
        LIST_FOR_EACH_ENTRY( thread, &process->thread_list, struct thread, proc_entry )
            release_thread_desktop( thread, 0 );
        process->is_system = 1;
        if (!--user_processes && !shutdown_stage && master_socket_timeout != TIMEOUT_INFINITE)
            shutdown_timeout = add_timeout_user( master_socket_timeout, server_shutdown_timeout, NULL );
    }
    release_object( process );
}

/* is the token the primary token of a process? */
int is_process_token( struct token *token )
{
    struct process *process;

    LIST_FOR_EACH_ENTRY( process, &process_list, struct process, entry )
        if (process->token == token) return 1;
    return 0;
}

/* A token stopped keeping the system group while processes run with it (its integrity level fell below Medium):
 * they lose the raised file access now, as a new process with it would (a process that lowered its own token drops
 * its Unix group too, ntdll's sysrun_drop_group_if_lowered) */
void processes_lose_system_group( struct token *token )
{
    struct process *process;

    LIST_FOR_EACH_ENTRY( process, &process_list, struct process, entry )
        if (process->token == token) process->peer_gid = -1;
}

/* grant a process a primary admin token with Default elevation */
DECL_HANDLER(grant_process_admin_token)
{
    struct process *process;
    struct token *token;

    /* Any process could elevate itself with this request; only a TCB caller may while elevation is enforced, and none that is narrowed:
     * a restricted copy of an administrator's token holds the privilege, may enable it, and would get a whole token here */
    if (elevation_enforced() && (!token_has_privilege( current->process->token, SeTcbPrivilege ) ||
                                 !token_keeps_system_group( current->process->token )))
    {
        set_error( STATUS_PRIVILEGE_NOT_HELD );
        return;
    }

    if (elevation_enforced() && standard_user_session)
    {
        set_error( STATUS_ACCESS_DENIED );
        return;
    }

    if (!(process = get_process_from_handle( req->handle, PROCESS_SET_INFORMATION )))
        return;

    if ((token = token_create_admin( TRUE, SecurityIdentification,
                                     TokenElevationTypeDefault, default_session_id )))
    {
        /* the granted token belongs to the same logon as the process's current token */
        token_copy_auth_id( token, process->token );
        release_object( process->token );
        process->token = token;
    }
    release_object( process );
}

/* create a new job object */
DECL_HANDLER(create_job)
{
    struct object_params params = { .ops = &job_ops, .access = req->access };

    if (!get_req_object_attributes( &params )) return;
    reply->handle = create_named_obj_handle( current->process, &params );
    if (params.root) release_object( params.root );
}

/* open a job object */
DECL_HANDLER(open_job)
{
    reply->handle = open_object( current->process, req->rootdir, req->access,
                                 &job_ops, get_req_unicode_str(), req->attributes );
}

/* assign a job object to a process */
DECL_HANDLER(assign_job)
{
    struct process *process;
    struct job *job = get_job_obj( current->process, req->job, JOB_OBJECT_ASSIGN_PROCESS );

    if (!job) return;

    /* WineExplorer B216 step 2: a process of another server cannot join a job here (jobs across servers are not
     * served, docs/SESSION0_USER_LAUNCH.md, section 6) */
    if (x_is_remote_handle( req->process ))
    {
        set_error( STATUS_ACCESS_DENIED );
        release_object( job );
        return;
    }
    if ((process = get_process_from_handle( req->process, PROCESS_SET_QUOTA | PROCESS_TERMINATE )))
    {
        if (!process->running_threads) set_error( STATUS_PROCESS_IS_TERMINATING );
        else add_job_process( job, process );
        release_object( process );
    }
    release_object( job );
}


/* check if a process is associated with a job */
DECL_HANDLER(process_in_job)
{
    struct process *process;
    struct job *job;

    /* PROCESS_QUERY_LIMITED_INFORMATION is enough (documented, and measured on Windows 11) */
    if (!(process = get_process_from_handle( req->process, PROCESS_QUERY_LIMITED_INFORMATION )))
        return;

    if (!req->job)
    {
        set_error( process->job ? STATUS_PROCESS_IN_JOB : STATUS_PROCESS_NOT_IN_JOB );
    }
    else if ((job = get_job_obj( current->process, req->job, JOB_OBJECT_QUERY )))
    {
        set_error( process_in_job( job, process ) ? STATUS_PROCESS_IN_JOB : STATUS_PROCESS_NOT_IN_JOB );
        release_object( job );
    }
    release_object( process );
}

/* retrieve information about a job */
DECL_HANDLER(get_job_info)
{
    struct job *job;
    process_id_t *pids;
    data_size_t len;

    if (!req->handle && current->process->job) job = (struct job *)grab_object( current->process->job );
    else
    {
        job = get_job_obj( current->process, req->handle, JOB_OBJECT_QUERY );
        if (!job) return;
    }

    reply->total_processes = job->total_processes;
    reply->active_processes = job->num_processes;

    len = min( get_reply_max_size(), reply->active_processes * sizeof(*pids) );
    if (len && ((pids = set_reply_data_size( len ))))
        get_job_pids( job, pids, pids + len / sizeof(*pids) );

    release_object( job );
}

/* terminate all processes associated with the job */
DECL_HANDLER(terminate_job)
{
    struct job *job = get_job_obj( current->process, req->handle, JOB_OBJECT_TERMINATE );

    if (!job) return;

    terminate_job( job, req->status );
    release_object( job );
}

/* update limits of the job object */
DECL_HANDLER(set_job_limits)
{
    struct job *job = get_job_obj( current->process, req->handle, JOB_OBJECT_SET_ATTRIBUTES );

    if (!job) return;

    job->limit_flags = req->limit_flags;
    release_object( job );
}

/* set the jobs completion port */
DECL_HANDLER(set_job_completion_port)
{
    struct job *job = get_job_obj( current->process, req->job, JOB_OBJECT_SET_ATTRIBUTES );

    if (!job) return;

    if (!req->port)
    {
        if (job->completion_port)
        {
            release_object( job->completion_port );
            job->completion_port = NULL;
        }
    }
    else if (!job->completion_port)
    {
        job->completion_port = get_completion_obj( current->process, req->port, IO_COMPLETION_MODIFY_STATE );
        job->completion_key = req->key;

        add_job_completion_existing_processes( job, job );
    }
    else
        set_error( STATUS_INVALID_PARAMETER );

    release_object( job );
}

/* Suspend a process */
DECL_HANDLER(suspend_process)
{
    struct process *process;

    if ((process = get_process_from_handle( req->handle, PROCESS_SUSPEND_RESUME )))
    {
        struct list *ptr, *next;

        LIST_FOR_EACH_SAFE( ptr, next, &process->thread_list )
        {
            struct thread *thread = LIST_ENTRY( ptr, struct thread, proc_entry );
            if (!thread->bypass_proc_suspend) suspend_thread( thread );
        }

        release_object( process );
    }
}

/* Resume a process */
DECL_HANDLER(resume_process)
{
    struct process *process;

    if ((process = get_process_from_handle( req->handle, PROCESS_SUSPEND_RESUME )))
    {
        struct list *ptr, *next;

        LIST_FOR_EACH_SAFE( ptr, next, &process->thread_list )
        {
            struct thread *thread = LIST_ENTRY( ptr, struct thread, proc_entry );
            if (!thread->bypass_proc_suspend) resume_thread( thread );
        }

        release_object( process );
    }
}

/* Get a list of processes and threads currently running */
DECL_HANDLER(list_processes)
{
    struct process *process;
    struct thread *thread;
    unsigned int pos = 0;
    char *buffer;

    reply->process_count = 0;
    reply->total_thread_count = 0;
    reply->total_name_len = 0;
    reply->info_size = 0;

    LIST_FOR_EACH_ENTRY( process, &process_list, struct process, entry )
    {
        reply->info_size = (reply->info_size + 7) & ~7;
        reply->info_size += sizeof(struct process_info) + process->imagelen;
        reply->info_size = (reply->info_size + 7) & ~7;
        reply->info_size += process->user_threads * sizeof(struct thread_info);
        reply->process_count++;
        reply->total_thread_count += process->user_threads;
        reply->total_name_len += process->imagelen;
    }

    if (reply->info_size > get_reply_max_size())
    {
        set_error( STATUS_INFO_LENGTH_MISMATCH );
        return;
    }

    if (!(buffer = set_reply_data_size( reply->info_size ))) return;

    memset( buffer, 0, reply->info_size );
    LIST_FOR_EACH_ENTRY( process, &process_list, struct process, entry )
    {
        struct process_info *process_info;

        pos = (pos + 7) & ~7;
        process_info = (struct process_info *)(buffer + pos);
        process_info->start_time = process->start_time;
        process_info->name_len = process->imagelen;
        process_info->thread_count = process->user_threads;
        process_info->priority = process->priority;
        process_info->pid = process->id;
        process_info->parent_pid = process->parent_id;
        process_info->session_id = process->session_id;
        process_info->handle_count = get_handle_table_count(process);
        process_info->unix_pid = process->unix_pid;
        pos += sizeof(*process_info);
        memcpy( buffer + pos, process->image, process->imagelen );
        pos += process->imagelen;
        pos = (pos + 7) & ~7;
        LIST_FOR_EACH_ENTRY( thread, &process->thread_list, struct thread, proc_entry )
        {
            struct thread_info *thread_info = (struct thread_info *)(buffer + pos);

            if (thread->is_system) continue;
            thread_info->start_time = thread->creation_time;
            thread_info->tid = thread->id;
            thread_info->base_priority = thread->base_priority;
            thread_info->current_priority = get_effective_thread_priority( thread );
            thread_info->unix_tid = thread->unix_tid;
            thread_info->entry_point = thread->entry_point;
            thread_info->teb = thread->teb;
            pos += sizeof(*thread_info);
        }
    }
}
