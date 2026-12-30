/*
 * Server-side thread management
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
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <unistd.h>
#include <time.h>
#include <poll.h>
#ifdef HAVE_SCHED_H
/* FreeBSD needs this for cpu_set_t instead of its cpuset_t */
#define _WITH_CPU_SET_T
#include <sched.h>
#endif
#ifdef HAVE_SYS_RESOURCE_H
#include <sys/resource.h>
#endif
#ifdef __APPLE__
#include <mach/mach_init.h>
#include <mach/mach_time.h>
#include <mach/mach_port.h>
#include <mach/thread_act.h>
#endif

#include "ntstatus.h"
#include "windef.h"
#include "winternl.h"
#include "ddk/wdm.h"

#include "file.h"
#include "handle.h"
#include "process.h"
#include "thread.h"
#include "request.h"
#include "user.h"
#include "security.h"
#include "sysrun.h"
#include "session0.h"


/* thread queues */

struct thread_wait
{
    struct thread_wait     *next;       /* next wait structure for this thread */
    struct thread          *thread;     /* owner thread */
    int                     count;      /* count of objects */
    int                     flags;
    int                     abandoned;
    enum select_opcode      select;
    client_ptr_t            key;        /* wait key for keyed events */
    client_ptr_t            cookie;     /* magic cookie to return to client */
    abstime_t               when;
    struct timeout_user    *user;
    int                     status;     /* status to return (unless STATUS_PENDING) */
    /* WineExplorer X1: a wait with no thread, for a waiter in another server */
    struct remote_owner     remote;     /* the remote waiter's identity */
    remote_wait_done_fn     remote_done;/* called once when the remote wait is satisfied */
    void                   *remote_ctx;
    int                     x_holder;   /* WineExplorer X1: a wait on a session's remote wait call (x_wait_route) */
    struct wait_queue_entry queues[1];
};

/* asynchronous procedure calls */

struct thread_apc
{
    struct object       obj;      /* object header */
    struct object      *sync;     /* sync object for wait/signal */
    struct list         entry;    /* queue linked list */
    struct thread      *caller;   /* thread that queued this apc */
    struct object      *owner;    /* object that queued this apc */
    struct reserve     *reserve;  /* reserve object associated with apc object */
    int                 executed; /* has it been executed by the client? */
    union apc_call      call;     /* call arguments */
    union apc_result    result;   /* call results once executed */
};

static void thread_apc_dump( struct object *obj, int verbose );
static struct object *thread_apc_get_sync( struct object *obj );
static void thread_apc_destroy( struct object *obj );
static void clear_apc_queue( struct list *queue );

static const struct object_ops thread_apc_ops =
{
    .size     = sizeof(struct thread_apc),
    .type     = &no_type,
    .dump     = thread_apc_dump,
    .get_sync = thread_apc_get_sync,
    .destroy  = thread_apc_destroy,
};


/* thread CPU context */

struct context
{
    struct object           obj;        /* object header */
    struct object          *sync;       /* sync object for wait/signal */
    unsigned int            status;     /* status of the context */
    int                     cooperative;/* waiting for the cooperative suspend */
    struct context_data     regs[2];    /* context data */
};
#define CTX_NATIVE  0  /* context for native machine */
#define CTX_WOW     1  /* context if thread is inside WoW */

/* flags for registers that always need to be set from the server side */
static const unsigned int system_flags = SERVER_CTX_DEBUG_REGISTERS;

static void context_dump( struct object *obj, int verbose );
static struct object *context_get_sync( struct object *obj );
static void context_destroy( struct object *obj );

static const struct object_ops context_ops =
{
    .size     = sizeof(struct context),
    .type     = &no_type,
    .dump     = context_dump,
    .get_sync = context_get_sync,
    .destroy  = context_destroy,
};


/* thread operations */

static const WCHAR thread_name[] = {'T','h','r','e','a','d'};

struct type_descr thread_type =
{
    { thread_name, sizeof(thread_name) },   /* name */
    THREAD_ALL_ACCESS,                      /* valid_access */
    {                                       /* mapping */
        STANDARD_RIGHTS_READ | THREAD_QUERY_INFORMATION | THREAD_GET_CONTEXT,
        STANDARD_RIGHTS_WRITE | THREAD_SET_LIMITED_INFORMATION | THREAD_SET_INFORMATION
        | THREAD_SET_CONTEXT | THREAD_SUSPEND_RESUME | THREAD_TERMINATE | 0x04,
        STANDARD_RIGHTS_EXECUTE | SYNCHRONIZE | THREAD_RESUME | THREAD_QUERY_LIMITED_INFORMATION,
        THREAD_ALL_ACCESS
    },
};

static void thread_dump( struct object *obj, int verbose );
static struct object *thread_get_sync( struct object *obj );
static unsigned int thread_map_access( struct object *obj, unsigned int access );
static void thread_poll_event( struct fd *fd, int event );
static struct list *thread_get_kernel_obj_list( struct object *obj );
static void thread_destroy( struct object *obj );

static const struct object_ops thread_ops =
{
    .size                = sizeof(struct thread),
    .type                = &thread_type,
    .dump                = thread_dump,
    .get_sync            = thread_get_sync,
    .map_access          = thread_map_access,
    .get_kernel_obj_list = thread_get_kernel_obj_list,
    .destroy             = thread_destroy,
};

static const struct fd_ops thread_fd_ops =
{
    .poll_event = thread_poll_event,
};

static struct list thread_list = LIST_INIT(thread_list);

#if defined(__linux__) && defined(RLIMIT_NICE)
static int nice_limit;

void init_threading(void)
{
    struct rlimit rlimit;

    /* if wineserver has cap_sys_nice we are unlimited, but leave -20 to the user */
    if (!setpriority( PRIO_PROCESS, getpid(), -20 )) nice_limit = -19;
    setpriority( PRIO_PROCESS, getpid(), 0 );

    if (!nice_limit && !getrlimit( RLIMIT_NICE, &rlimit ))
    {
        rlimit.rlim_cur = rlimit.rlim_max;
        setrlimit( RLIMIT_NICE, &rlimit );
        if (rlimit.rlim_max <= 40) nice_limit = 20 - rlimit.rlim_max;
        else if (rlimit.rlim_max == -1) nice_limit = -20;
        if (nice_limit >= 0 && debug_level) fprintf(stderr, "wine: RLIMIT_NICE is <= 20, unable to use setpriority safely\n");
    }
    if (nice_limit < 0 && debug_level) fprintf(stderr, "wine: Using setpriority to control niceness in the [%d,%d] range\n", nice_limit, -nice_limit );
    /* what the server does is done in the kernel on Windows and never waits behind the threads it serves: the server
     * gets the highest priority a thread can have here. On a busy machine every call waited for a processor */
    if (nice_limit < 0) setpriority( PRIO_PROCESS, getpid(), nice_limit );
}

static void apply_thread_priority( struct thread *thread )
{
    int min = -nice_limit, max = nice_limit, range = max - min, niceness;
    int effective_priority = get_effective_thread_priority( thread );

    if (nice_limit >= 0) return;

    /* FIXME: handle realtime priorities using SCHED_RR if possible */
    if (effective_priority >= LOW_REALTIME_PRIORITY) effective_priority = LOW_REALTIME_PRIORITY - 1;
    /* map an NT application band [1,15] priority to [-nice_limit, nice_limit] */
    niceness = (min + (effective_priority - 1) * range / 14);
    setpriority( PRIO_PROCESS, thread->unix_tid, niceness );
}

#elif defined(__APPLE__)
static unsigned int mach_ticks_per_second;

void init_threading(void)
{
    struct mach_timebase_info tb_info;
    if (mach_timebase_info( &tb_info ) == KERN_SUCCESS)
    {
        mach_ticks_per_second = (tb_info.denom * 1000000000U) / tb_info.numer;
    }
    else
    {
        const unsigned int best_guess = 24000000U;
        mach_ticks_per_second = best_guess;
    }
}

static int get_mach_importance( int effective_priority )
{
    int min = -31, max = 32, range = max - min;
    return min + (effective_priority - 1) * range / 14;
}

static void apply_thread_priority( struct thread *thread )
{
    kern_return_t kr;
    mach_msg_type_name_t type;
    int throughput_qos, latency_qos;
    struct thread_extended_policy thread_extended_policy;
    struct thread_precedence_policy thread_precedence_policy;
    mach_port_t thread_port, process_port = thread->process->trace_data;
    int effective_priority = get_effective_thread_priority( thread );

    if (!process_port) return;
    kr = mach_port_extract_right( process_port, thread->unix_tid,
                                  MACH_MSG_TYPE_COPY_SEND, &thread_port, &type );
    if (kr != KERN_SUCCESS) return;
    /* effective priority 15 is for time-critical threads, so not compute-bound */
    thread_extended_policy.timeshare = effective_priority > 14 ? 0 : 1;
    thread_precedence_policy.importance = get_mach_importance( effective_priority );
    /* adapted from the QoS table at xnu/osfmk/kern/thread_policy.c */
    switch (thread->base_priority)
    {
    case THREAD_PRIORITY_IDLE: /* THREAD_QOS_MAINTENANCE */
    case THREAD_PRIORITY_LOWEST: /* THREAD_QOS_BACKGROUND */
        throughput_qos = THROUGHPUT_QOS_TIER_5;
        latency_qos = LATENCY_QOS_TIER_3;
        break;
    case THREAD_PRIORITY_BELOW_NORMAL: /* THREAD_QOS_UTILITY */
        throughput_qos = THROUGHPUT_QOS_TIER_2;
        latency_qos = LATENCY_QOS_TIER_3;
        break;
    case THREAD_PRIORITY_NORMAL: /* THREAD_QOS_LEGACY */
    case THREAD_PRIORITY_ABOVE_NORMAL: /* THREAD_QOS_USER_INITIATED */
        throughput_qos = THROUGHPUT_QOS_TIER_1;
        latency_qos = LATENCY_QOS_TIER_1;
        break;
    case THREAD_PRIORITY_HIGHEST: /* THREAD_QOS_USER_INTERACTIVE */
        throughput_qos = THROUGHPUT_QOS_TIER_0;
        latency_qos = LATENCY_QOS_TIER_0;
        break;
    case THREAD_PRIORITY_TIME_CRITICAL:
    default: /* THREAD_QOS_UNSPECIFIED */
        throughput_qos = THROUGHPUT_QOS_TIER_UNSPECIFIED;
        latency_qos = LATENCY_QOS_TIER_UNSPECIFIED;
        break;
    }
    /* QOS_UNSPECIFIED is assigned the highest tier available, so it does not provide a limit */
    if (effective_priority >= LOW_REALTIME_PRIORITY || effective_priority > thread->priority)
    {
        throughput_qos = THROUGHPUT_QOS_TIER_UNSPECIFIED;
        latency_qos = LATENCY_QOS_TIER_UNSPECIFIED;
    }

    thread_policy_set( thread_port, THREAD_LATENCY_QOS_POLICY, (thread_policy_t)&latency_qos,
                       THREAD_LATENCY_QOS_POLICY_COUNT );
    thread_policy_set( thread_port, THREAD_THROUGHPUT_QOS_POLICY, (thread_policy_t)&throughput_qos,
                       THREAD_THROUGHPUT_QOS_POLICY_COUNT );
    thread_policy_set( thread_port, THREAD_EXTENDED_POLICY, (thread_policy_t)&thread_extended_policy,
                       THREAD_EXTENDED_POLICY_COUNT );
    thread_policy_set( thread_port, THREAD_PRECEDENCE_POLICY, (thread_policy_t)&thread_precedence_policy,
                       THREAD_PRECEDENCE_POLICY_COUNT );
    if (effective_priority >= LOW_REALTIME_PRIORITY)
    {
        /* For realtime threads we are requesting from the scheduler to be moved
         * into the Mach realtime band (96-127) above the kernel.
         * The scheduler will bump us back into the application band though if we
         * lie too much about our computation constraints...
         * The maximum available amount of resources granted in that band is using
         * half of the available bus cycles, and computation (nominally 1/10 of
         * the time constraint) is a hint to the scheduler where to place our
         * realtime threads relative to each other.
         * If someone is violating the time contraint policy, they will be moved
         * back where they were (non-timeshare application band with very high
         * importance), which is on XNU equivalent to setting SCHED_RR with the
         * pthread API. */
        struct thread_time_constraint_policy thread_time_constraint_policy;
        int realtime_priority = effective_priority - LOW_REALTIME_PRIORITY + 1;
        unsigned int max_constraint = mach_ticks_per_second / 2;
        unsigned int max_computation = max_constraint / 10;
        /* unfortunately we can't give a hint for the periodicity of calculations */
        thread_time_constraint_policy.period = 0;
        thread_time_constraint_policy.constraint = max_constraint;
        thread_time_constraint_policy.computation = realtime_priority * max_computation / 16;
        thread_time_constraint_policy.preemptible = effective_priority == HIGH_PRIORITY ? 0 : 1;
        thread_policy_set( thread_port, THREAD_TIME_CONSTRAINT_POLICY,
                           (thread_policy_t)&thread_time_constraint_policy,
                           THREAD_TIME_CONSTRAINT_POLICY_COUNT );
    }
    mach_port_deallocate( mach_task_self(), thread_port );
}

#else

void init_threading(void)
{
}

static void apply_thread_priority( struct thread *thread )
{
}

#endif

/* initialize the structure for a newly allocated thread */
static inline void init_thread_structure( struct thread *thread )
{
    int i;

    thread->sync            = NULL;
    thread->alert_sync      = NULL;
    thread->unix_pid        = -1;  /* not known yet */
    thread->unix_tid        = -1;  /* not known yet */
    thread->context         = NULL;
    thread->teb             = 0;
    thread->entry_point     = 0;
    thread->system_regs     = 0;
    thread->queue           = NULL;
    thread->wait            = NULL;
    thread->error           = 0;
    thread->req_data        = NULL;
    thread->req_toread      = 0;
    thread->reply_data      = NULL;
    thread->reply_towrite   = 0;
    thread->request_fd      = NULL;
    thread->reply_fd        = NULL;
    thread->wait_fd         = NULL;
    thread->state           = RUNNING;
    thread->exit_code       = 0;
    thread->priority        = 0;
    thread->base_priority   = 0;
    thread->page_priority   = 5;
    thread->io_priority     = 2;  /* IoPriorityNormal */
    thread->exec_state      = ES_CONTINUOUS;
    thread->disable_boost   = 0;
    thread->suspend         = 0;
    thread->dbg_hidden      = 0;
    thread->bypass_proc_suspend = 0;
    thread->is_system       = 0;
    thread->desktop_users   = 0;
    thread->token           = NULL;
    thread->desc            = NULL;
    thread->desc_len        = 0;

    thread->creation_time = current_time;
    thread->exit_time     = 0;
    thread->completion_wait = NULL;

    list_init( &thread->mutex_list );
    list_init( &thread->d3dkmt_mutexes );
    list_init( &thread->system_apc );
    list_init( &thread->user_apc );
    list_init( &thread->kernel_object );

    for (i = 0; i < MAX_INFLIGHT_FDS; i++)
        thread->inflight[i].server = thread->inflight[i].client = -1;
}

static inline int is_thread_suspended( struct thread *thread )
{
    if (thread->context && thread->context->cooperative) return 0;
    if (thread->suspend) return 1;
    return !thread->bypass_proc_suspend && thread->process->suspend;
}

/* check if address looks valid for a client-side data structure (TEB etc.) */
static inline int is_valid_address( client_ptr_t addr )
{
    return addr && !(addr % sizeof(int));
}


/* dump a context on stdout for debugging purposes */
static void context_dump( struct object *obj, int verbose )
{
    struct context *context = (struct context *)obj;
    assert( obj->ops == &context_ops );

    fprintf( stderr, "context flags=%x/%x\n",
             context->regs[CTX_NATIVE].flags, context->regs[CTX_WOW].flags );
}


static struct object *context_get_sync( struct object *obj )
{
    struct context *context = (struct context *)obj;
    assert( obj->ops == &context_ops );
    return grab_object( context->sync );
}

static void context_destroy( struct object *obj )
{
    struct context *context = (struct context *)obj;
    assert( obj->ops == &context_ops );
    if (context->sync) release_object( context->sync );
}

static struct context *create_thread_context( struct thread *thread )
{
    struct context *context;
    if (!(context = alloc_object( &context_ops ))) return NULL;
    context->sync        = NULL;
    context->status      = STATUS_PENDING;
    context->cooperative = 0;
    memset( &context->regs, 0, sizeof(context->regs) );
    context->regs[CTX_NATIVE].machine = native_machine;

    if (!(context->sync = create_internal_sync( 1, 0 )))
    {
        release_object( context );
        return NULL;
    }

    return context;
}


/* create a new thread */
struct thread *create_thread( int fd, struct process *process, const struct security_descriptor *sd )
{
    struct desktop *desktop;
    struct thread *thread;
    int request_pipe[2];

    if (fd == -1)
    {
        if (pipe( request_pipe ) == -1)
        {
            file_set_error();
            return NULL;
        }
        if (send_client_fd( process, request_pipe[1], SERVER_PROTOCOL_VERSION ) == -1)
        {
            close( request_pipe[0] );
            close( request_pipe[1] );
            return NULL;
        }
        close( request_pipe[1] );
        fd = request_pipe[0];
    }

    /* an exited process (end_time set by process_killed) is not marked terminating but has no handle table, views
     * or desktop left: refuse it here too, so every caller of create_thread is covered (B247) */
    if (process->is_terminating || process->end_time)
    {
        close( fd );
        set_error( STATUS_PROCESS_IS_TERMINATING );
        return NULL;
    }

    if (!(thread = alloc_object( &thread_ops )))
    {
        close( fd );
        return NULL;
    }

    init_thread_structure( thread );

    thread->process = (struct process *)grab_object( process );
    thread->desktop = 0;
    thread->affinity = process->affinity;
    thread->disable_boost = process->disable_boost;
    if (!current) current = thread;

    list_add_tail( &thread_list, &thread->entry );

    if (sd && !set_sd_defaults_from_token( &thread->obj, sd,
                                           OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION |
                                           DACL_SECURITY_INFORMATION | SACL_SECURITY_INFORMATION,
                                           process->token ))
    {
        close( fd );
        release_object( thread );
        return NULL;
    }
    if (!sysrun_thread_created( thread ))
    {
        close( fd );
        release_object( thread );
        return NULL;
    }
    /* B94: a thread that neither its creator nor the system role gave a descriptor gets its process token's, as on
     * Windows (owner, group, default DACL, integrity label with no-write-up and no-read-up); while elevation is
     * enforced */
    if (!thread->obj.sd && elevation_enforced() && process->token &&
        !token_set_process_sd( &thread->obj, process->token ))
    {
        close( fd );
        release_object( thread );
        return NULL;
    }
    if (!(thread->id = alloc_ptid( thread )))
    {
        close( fd );
        release_object( thread );
        return NULL;
    }
    if (!(thread->request_fd = create_anonymous_fd( &thread_fd_ops, fd, &thread->obj, 0 ))) goto error;
    if (!(thread->sync = create_internal_sync( 1, 0 ))) goto error;
    if (get_inproc_device_fd() >= 0 && !(thread->alert_sync = create_inproc_internal_sync( 1, 0 ))) goto error;

    if (process->desktop)
    {
        if (!(desktop = get_desktop_obj( process, process->desktop, 0 ))) clear_error();  /* ignore errors */
        else
        {
            set_thread_default_desktop( thread, desktop, process->desktop );
            release_object( desktop );
        }
    }

    set_fd_events( thread->request_fd, POLLIN );  /* start listening to events */
    return thread;

error:
    release_object( thread );
    return NULL;
}

/* handle a client event */
static void thread_poll_event( struct fd *fd, int event )
{
    struct thread *thread = get_fd_user( fd );
    assert( thread->obj.ops == &thread_ops );

    grab_object( thread );
    if (event & (POLLERR | POLLHUP)) kill_thread( thread, 0 );
    else if (event & POLLIN) read_request( thread );
    else if (event & POLLOUT) write_reply( thread );
    release_object( thread );
}

static struct list *thread_get_kernel_obj_list( struct object *obj )
{
    struct thread *thread = (struct thread *)obj;
    return &thread->kernel_object;
}

/* cleanup everything that is no longer needed by a dead thread */
/* used by destroy_thread and kill_thread */
static void cleanup_thread( struct thread *thread )
{
    int i;

    cleanup_thread_completion( thread );
    if (thread->context)
    {
        thread->context->status = STATUS_ACCESS_DENIED;
        signal_sync( thread->context->sync );
        release_object( thread->context );
        thread->context = NULL;
    }
    clear_apc_queue( &thread->system_apc );
    clear_apc_queue( &thread->user_apc );
    free( thread->req_data );
    free( thread->reply_data );
    if (thread->request_fd) release_object( thread->request_fd );
    if (thread->reply_fd) release_object( thread->reply_fd );
    if (thread->wait_fd) release_object( thread->wait_fd );
    cleanup_clipboard_thread(thread);
    destroy_thread_windows( thread );
    free_msg_queue( thread );
    release_thread_desktop( thread, 1 );
    for (i = 0; i < MAX_INFLIGHT_FDS; i++)
    {
        if (thread->inflight[i].client != -1)
        {
            close( thread->inflight[i].server );
            thread->inflight[i].client = thread->inflight[i].server = -1;
        }
    }
    free( thread->desc );
    thread->req_data = NULL;
    thread->reply_data = NULL;
    thread->request_fd = NULL;
    thread->reply_fd = NULL;
    thread->wait_fd = NULL;
    thread->desktop = 0;
    thread->desc = NULL;
    thread->desc_len = 0;
}

/* destroy a thread when its refcount is 0 */
static void thread_destroy( struct object *obj )
{
    struct thread *thread = (struct thread *)obj;
    assert( obj->ops == &thread_ops );

    list_remove( &thread->entry );
    cleanup_thread( thread );
    release_object( thread->process );
    if (thread->id) free_ptid( thread->id );
    if (thread->token) release_object( thread->token );
    if (thread->alert_sync) release_object( thread->alert_sync );
    if (thread->sync) release_object( thread->sync );
}

/* dump a thread on stdout for debugging purposes */
static void thread_dump( struct object *obj, int verbose )
{
    struct thread *thread = (struct thread *)obj;
    assert( obj->ops == &thread_ops );

    fprintf( stderr, "Thread id=%04x unix pid=%d unix tid=%d state=%d\n",
             thread->id, thread->unix_pid, thread->unix_tid, thread->state );
}

static struct object *thread_get_sync( struct object *obj )
{
    struct thread *thread = (struct thread *)obj;
    assert( obj->ops == &thread_ops );
    return grab_object( thread->sync );
}

static unsigned int thread_map_access( struct object *obj, unsigned int access )
{
    access = default_map_access( obj, access );
    if (access & THREAD_QUERY_INFORMATION) access |= THREAD_QUERY_LIMITED_INFORMATION;
    if (access & THREAD_SET_INFORMATION) access |= THREAD_SET_LIMITED_INFORMATION;
    /* like Windows (8 and later), the right to suspend and resume implies the right to resume */
    if (access & THREAD_SUSPEND_RESUME) access |= THREAD_RESUME;
    return access;
}

static void thread_apc_dump( struct object *obj, int verbose )
{
    struct thread_apc *apc = (struct thread_apc *)obj;
    assert( obj->ops == &thread_apc_ops );

    fprintf( stderr, "APC owner=%p type=%u\n", apc->owner, apc->call.type );
}

static struct object *thread_apc_get_sync( struct object *obj )
{
    struct thread_apc *apc = (struct thread_apc *)obj;
    assert( obj->ops == &thread_apc_ops );
    return grab_object( apc->sync );
}

static void thread_apc_destroy( struct object *obj )
{
    struct thread_apc *apc = (struct thread_apc *)obj;

    if (apc->caller) release_object( apc->caller );
    if (apc->owner)
    {
        if (apc->result.type == APC_ASYNC_IO)
            async_set_result( apc->owner, apc->result.async_io.status, apc->result.async_io.total );
        else if (apc->call.type == APC_ASYNC_IO)
            async_set_result( apc->owner, apc->call.async_io.status, 0 );
        release_object( apc->owner );
    }
    if (apc->sync) release_object( apc->sync );
    reserve_obj_unbind( apc->reserve );
}

/* queue an async procedure call */
static struct thread_apc *create_apc( struct object *owner, const union apc_call *call_data )
{
    struct thread_apc *apc;

    if ((apc = alloc_object( &thread_apc_ops )))
    {
        apc->sync        = NULL;
        if (call_data) apc->call = *call_data;
        else apc->call.type = APC_NONE;
        apc->caller      = NULL;
        apc->owner       = owner;
        apc->reserve     = NULL;
        apc->executed    = 0;
        apc->result.type = APC_NONE;
        if (owner) grab_object( owner );

        if (!(apc->sync = create_internal_sync( 1, 0 )))
        {
            release_object( apc );
            return NULL;
        }
    }
    return apc;
}

/* get a thread pointer from a thread id (and increment the refcount) */
struct thread *get_thread_from_id( thread_id_t id )
{
    struct object *obj = get_ptid_entry( id );

    if (obj && obj->ops == &thread_ops) return (struct thread *)grab_object( obj );
    set_error( STATUS_INVALID_CID );
    return NULL;
}

/* is obj a thread of process? (E1-S18e R8 dialog protection) */
int thread_of_process( struct object *obj, struct process *process )
{
    return obj->ops == &thread_ops && ((struct thread *)obj)->process == process;
}

/* get a thread from a handle (and increment the refcount) */
struct thread *get_thread_from_handle( obj_handle_t handle, unsigned int access )
{
    return (struct thread *)get_handle_obj( current->process, handle,
                                            access, &thread_ops );
}

/* find a thread from a Unix tid */
struct thread *get_thread_from_tid( int tid )
{
    struct thread *thread;

    LIST_FOR_EACH_ENTRY( thread, &thread_list, struct thread, entry )
    {
        if (thread->unix_tid == tid) return thread;
    }
    return NULL;
}

/* find a thread from a Unix pid */
struct thread *get_thread_from_pid( int pid )
{
    struct thread *thread;

    LIST_FOR_EACH_ENTRY( thread, &thread_list, struct thread, entry )
    {
        if (thread->unix_pid == pid) return thread;
    }
    return NULL;
}

int set_thread_affinity( struct thread *thread, affinity_t affinity )
{
    int ret = 0;
#ifdef HAVE_SCHED_SETAFFINITY
    if (thread->unix_tid != -1)
    {
        cpu_set_t set;
        int i;
        affinity_t mask;

        CPU_ZERO( &set );
        for (i = 0, mask = 1; mask; i++, mask <<= 1)
            if (affinity & mask) CPU_SET( i, &set );

        ret = sched_setaffinity( thread->unix_tid, sizeof(set), &set );
    }
#endif
    if (!ret) thread->affinity = affinity;
    return ret;
}

affinity_t get_thread_affinity( struct thread *thread )
{
    affinity_t mask = 0;
#ifdef HAVE_SCHED_SETAFFINITY
    if (thread->unix_tid != -1)
    {
        cpu_set_t set;
        unsigned int i;

        if (!sched_getaffinity( thread->unix_tid, sizeof(set), &set ))
            for (i = 0; i < 8 * sizeof(mask); i++)
                if (CPU_ISSET( i, &set )) mask |= (affinity_t)1 << i;
    }
#endif
    if (!mask) mask = ~(affinity_t)0;
    return mask;
}

int get_effective_thread_priority( struct thread *thread )
{
    int priority = thread->priority;

    if (thread->disable_boost || priority >= LOW_REALTIME_PRIORITY)
        return priority;

    if (get_process_first_thread( thread->process ) == thread)
        priority++;

    return min( priority, LOW_REALTIME_PRIORITY - 1 );
}

unsigned int set_thread_priority( struct thread *thread, int priority )
{
    int priority_class = thread->process->priority;

    if (priority < LOW_PRIORITY + 1 || priority > HIGH_PRIORITY) return STATUS_INVALID_PARAMETER;
    if (priority_class != PROCESS_PRIOCLASS_REALTIME && priority >= LOW_REALTIME_PRIORITY) return STATUS_PRIVILEGE_NOT_HELD;

    thread->priority = priority;

    /* if thread is gone or hasn't started yet, this will be called again from init_thread with a unix_tid */
    if (thread->state == RUNNING && thread->unix_tid != -1) apply_thread_priority( thread );

    return STATUS_SUCCESS;
}

#define THREAD_PRIORITY_REALTIME_HIGHEST 6
#define THREAD_PRIORITY_REALTIME_LOWEST -7

/* sets the thread base priority level, relative to its process base priority */
unsigned int set_thread_base_priority( struct thread *thread, int base_priority )
{
    int priority;
    int is_realtime = thread->process->priority == PROCESS_PRIOCLASS_REALTIME;

    if (base_priority != THREAD_PRIORITY_IDLE && base_priority != THREAD_PRIORITY_TIME_CRITICAL)
    {
        int min = is_realtime ? THREAD_PRIORITY_REALTIME_LOWEST : THREAD_PRIORITY_LOWEST;
        int max = is_realtime ? THREAD_PRIORITY_REALTIME_HIGHEST : THREAD_PRIORITY_HIGHEST;

        if (base_priority < min || base_priority > max)
            return STATUS_INVALID_PARAMETER;
    }

    thread->base_priority = base_priority;

    switch (base_priority)
    {
    case THREAD_PRIORITY_IDLE:
        priority = is_realtime ? LOW_REALTIME_PRIORITY : LOW_PRIORITY + 1;
        break;
    case THREAD_PRIORITY_TIME_CRITICAL:
        priority = is_realtime ? HIGH_PRIORITY : LOW_REALTIME_PRIORITY - 1;
        break;
    default:
        priority = thread->process->base_priority + base_priority;
        break;
    }

    return set_thread_priority( thread, priority );
}

void set_thread_disable_boost( struct thread *thread, int disable_boost )
{
    thread->disable_boost = disable_boost;
    apply_thread_priority( thread );
}

/* set all information about a thread */
static void set_thread_info( struct thread *thread,
                             const struct set_thread_info_request *req )
{
    if (req->mask & SET_THREAD_INFO_PRIORITY)
    {
        unsigned int status = set_thread_priority( thread, req->priority );
        if (status) set_error( status );
    }
    if (req->mask & SET_THREAD_INFO_BASE_PRIORITY)
    {
        unsigned int status = set_thread_base_priority( thread, req->base_priority );
        if (status) set_error( status );
    }
    if (req->mask & SET_THREAD_INFO_AFFINITY)
    {
        affinity_t affinity = req->affinity & req->system_affinity;
        if (!affinity || (affinity & thread->process->affinity) != affinity)
            set_error( STATUS_INVALID_PARAMETER );
        else if (thread->state == TERMINATED)
            set_error( STATUS_THREAD_IS_TERMINATING );
        else if (set_thread_affinity( thread, affinity ))
            file_set_error();
    }
    else if (req->mask & SET_THREAD_INFO_GROUP_AFFINITY)
    {
        affinity_t affinity = req->affinity;
        if (!affinity) affinity = thread->process->affinity & req->system_affinity;
        if (affinity & ~req->system_affinity)
            set_error( STATUS_INVALID_PARAMETER );
        else if (thread->state == TERMINATED)
            set_error( STATUS_THREAD_IS_TERMINATING );
        else
        {
            if (affinity & ~thread->process->affinity) thread->process->affinity = ~0;
            if (set_thread_affinity( thread, affinity )) file_set_error();
        }
    }
    if (req->mask & SET_THREAD_INFO_TOKEN)
        security_set_thread_token( thread, req->token );
    if (req->mask & SET_THREAD_INFO_ENTRYPOINT)
        thread->entry_point = req->entry_point;
    if (req->mask & SET_THREAD_INFO_DBG_HIDDEN)
        thread->dbg_hidden = 1;
    if (req->mask & SET_THREAD_INFO_DISABLE_BOOST)
        set_thread_disable_boost( thread, req->disable_boost );
    if (req->mask & SET_THREAD_INFO_DESCRIPTION)
    {
        WCHAR *desc;
        data_size_t desc_len = get_req_data_size();

        if (desc_len)
        {
            if ((desc = mem_alloc( desc_len )))
            {
                memcpy( desc, get_req_data(), desc_len );
                free( thread->desc );
                thread->desc = desc;
                thread->desc_len = desc_len;
            }
        }
        else
        {
            free( thread->desc );
            thread->desc = NULL;
            thread->desc_len = 0;
        }
    }
}

/* stop a thread (at the Unix level) */
void stop_thread( struct thread *thread )
{
    if (thread->context) return;  /* already suspended, no need for a signal */
    if (!(thread->context = create_thread_context( thread ))) return;
    /* can't stop a thread while initialisation is in progress */
    if (is_process_init_done(thread->process)) send_thread_signal( thread, SIGUSR1 );
}

/* suspend a thread */
int suspend_thread( struct thread *thread )
{
    int old_count = thread->suspend;
    if (thread->suspend < MAXIMUM_SUSPEND_COUNT)
    {
        if (!is_thread_suspended( thread )) stop_thread( thread );
        thread->suspend++;
    }
    else set_error( STATUS_SUSPEND_COUNT_EXCEEDED );
    return old_count;
}

/* resume a thread */
int resume_thread( struct thread *thread )
{
    int old_count = thread->suspend;
    if (thread->suspend > 0)
    {
        if (thread->suspend == 1) thread->process->e1s_profile_unstarted = 0;
        if (!(--thread->suspend)) resume_delayed_debug_events( thread );
        if (!is_thread_suspended( thread )) wake_thread( thread );
    }
    return old_count;
}

/* add a thread to an object wait queue; return 1 if OK, 0 on error */
int add_queue( struct object *obj, struct wait_queue_entry *entry )
{
    list_add_tail( &obj->wait_queue, &entry->entry );
    return 1;
}

/* remove a thread from an object wait queue */
void remove_queue( struct object *obj, struct wait_queue_entry *entry )
{
    list_remove( &entry->entry );
}

struct thread *get_wait_queue_thread( struct wait_queue_entry *entry )
{
    return entry->wait->thread;
}

/* the identity of a remote waiter (WineExplorer X1); only for entries whose thread is NULL */
const struct remote_owner *get_wait_queue_remote_owner( struct wait_queue_entry *entry )
{
    assert( !entry->wait->thread );
    return &entry->wait->remote;
}

enum select_opcode get_wait_queue_select_op( struct wait_queue_entry *entry )
{
    return entry->wait->select;
}

client_ptr_t get_wait_queue_key( struct wait_queue_entry *entry )
{
    return entry->wait->key;
}

void make_wait_abandoned( struct wait_queue_entry *entry )
{
    entry->wait->abandoned = 1;
}

void set_wait_status( struct wait_queue_entry *entry, int status )
{
    entry->wait->status = status;
}

static void object_sync_satisfied( struct object *obj, struct wait_queue_entry *entry )
{
    struct object *sync = get_obj_sync( obj );
    if (sync->ops->satisfied) sync->ops->satisfied( sync, entry );
    release_object( sync );
}

static void object_sync_remove_queue( struct object *obj, struct wait_queue_entry *entry )
{
    struct object *sync = get_obj_sync( obj );
    sync->ops->remove_queue( sync, entry );
    release_object( sync );
}

static int object_sync_add_queue( struct object *obj, struct wait_queue_entry *entry )
{
    struct object *sync = get_obj_sync( obj );
    int ret = 0;

    if (sync->ops->add_queue) ret = sync->ops->add_queue( sync, entry );
    else set_error( STATUS_OBJECT_TYPE_MISMATCH );
    release_object( sync );
    return ret;
}

static int object_sync_signaled( struct object *obj, struct wait_queue_entry *entry )
{
    struct object *sync = get_obj_sync( obj );
    int ret = sync->ops->signaled( sync, entry );
    release_object( sync );
    return ret;
}

void signal_sync( struct object *obj )
{
    obj->ops->signal( obj, 0, 1 );
}

void reset_sync( struct object *obj )
{
    obj->ops->signal( obj, 0, 0 );
}

/* finish a wait that is no longer linked to its thread: satisfy the objects if status says so, then free it */
static unsigned int finish_wait( struct thread_wait *wait, unsigned int status )
{
    struct wait_queue_entry *entry;
    int i;

    if (status < wait->count)  /* wait satisfied, tell it to the objects */
    {
        wait->status = status;
        if (wait->select == SELECT_WAIT_ALL)
        {
            for (i = 0, entry = wait->queues; i < wait->count; i++, entry++)
                object_sync_satisfied( entry->obj, entry );
        }
        else
        {
            entry = wait->queues + status;
            object_sync_satisfied( entry->obj, entry );
        }
        status = wait->status;
        if (wait->abandoned) status += STATUS_ABANDONED_WAIT_0;
    }
    for (i = 0, entry = wait->queues; i < wait->count; i++, entry++)
    {
        object_sync_remove_queue( entry->obj, entry );
        release_object( entry->obj );
        entry->obj = NULL;
    }
    if (wait->user) remove_timeout_user( wait->user );
    free( wait );
    return status;
}

/* finish waiting */
static unsigned int end_wait( struct thread *thread, unsigned int status )
{
    struct thread_wait *wait = thread->wait;

    assert( wait );
    thread->wait = wait->next;
    return finish_wait( wait, status );
}

/* build the thread wait structure */
static int wait_on( const union select_op *select_op, unsigned int count, struct object *objects[],
                    int flags, abstime_t when )
{
    struct thread_wait *wait;
    struct wait_queue_entry *entry;
    unsigned int i;

    if (!(wait = mem_alloc( FIELD_OFFSET(struct thread_wait, queues[count]) ))) return 0;
    wait->next    = current->wait;
    wait->thread  = current;
    wait->count   = count;
    wait->flags   = flags;
    wait->select  = select_op->op;
    wait->cookie  = 0;
    wait->user    = NULL;
    wait->when = when;
    wait->abandoned = 0;
    wait->remote_done = NULL;
    wait->x_holder = 0;
    current->wait = wait;

    for (i = 0, entry = wait->queues; i < count; i++, entry++)
    {
        struct object *obj = objects[i];
        entry->wait = wait;
        if (!object_sync_add_queue( obj, entry ))
        {
            wait->count = i;
            end_wait( current, get_error() );
            return 0;
        }

        entry->obj = grab_object( obj );
    }

    return current->wait ? 1 : 0;
}

static int wait_on_handles( const union select_op *select_op, unsigned int count, const obj_handle_t *handles,
                            int flags, abstime_t when )
{
    struct object *objects[MAXIMUM_WAIT_OBJECTS];
    unsigned int i;
    int ret = 0;

    assert( count <= MAXIMUM_WAIT_OBJECTS );

    for (i = 0; i < count; i++)
        if (!(objects[i] = get_handle_obj( current->process, handles[i], SYNCHRONIZE, NULL )))
            break;

    /* WineExplorer X1: in a session, a wait on stand-ins for session 0's objects is a wait on one remote wait call;
     * BWO-12: in session 0, on stand-ins for events duplicated out of a session's process */
    if (i == count && (session0_client || session0_server))
    {
        unsigned int error;
        struct object *route = x_wait_route( objects, count, handles, select_op->op == SELECT_WAIT_ALL, flags, &error );

        if (route || error)
        {
            while (i > 0) release_object( objects[--i] );
            if (!route)
            {
                set_error( error );
                return 0;
            }
            if ((ret = wait_on( select_op, 1, &route, flags, when ))) current->wait->x_holder = 1;
            release_object( route );
            return ret;
        }
    }

    if (i == count) ret = wait_on( select_op, count, objects, flags, when );

    while (i > 0) release_object( objects[--i] );
    return ret;
}

/* check the objects of a wait: the index to satisfy, STATUS_WAIT_0 for a wait-all, or -1 */
static int check_wait_objects( struct thread_wait *wait )
{
    struct wait_queue_entry *entry;
    int i;

    if (wait->select == SELECT_WAIT_ALL)
    {
        int not_ok = 0;
        /* Note: we must check them all anyway, as some objects may
         * want to do something when signaled, even if others are not */
        for (i = 0, entry = wait->queues; i < wait->count; i++, entry++)
            not_ok |= !object_sync_signaled( entry->obj, entry );
        if (!not_ok) return STATUS_WAIT_0;
    }
    else
    {
        for (i = 0, entry = wait->queues; i < wait->count; i++, entry++)
            if (object_sync_signaled( entry->obj, entry )) return i;
    }
    return -1;
}

/* check if the thread waiting condition is satisfied */
static int check_wait( struct thread *thread )
{
    struct thread_wait *wait = thread->wait;
    int ret;

    assert( wait );

    if ((wait->flags & SELECT_INTERRUPTIBLE) && !list_empty( &thread->system_apc ))
        return STATUS_KERNEL_APC;

    if ((wait->flags & SELECT_COOPERATIVE_SUSPEND) && thread->context)
    {
        thread->context->cooperative = 1;
        return STATUS_THREAD_WAS_SUSPENDED;
    }

    /* Suspended threads may not acquire locks, but they can run system APCs */
    if (is_thread_suspended( thread )) return -1;

    if ((ret = check_wait_objects( wait )) != -1) return ret;

    if ((wait->flags & SELECT_ALERTABLE) && !list_empty(&thread->user_apc)) ret = STATUS_USER_APC;
    else if (wait->when >= 0 && wait->when <= current_time) ret = STATUS_TIMEOUT;
    else if (wait->when < 0 && -wait->when <= monotonic_time) ret = STATUS_TIMEOUT;
    else return -1;
    /* WineExplorer X1: a remote wait call is cancelled first; session 0's answer decides (the grant wins) */
    if (wait->x_holder && !x_wait_decided( wait->queues[0].obj, ret )) return -1;
    return ret;
}

/* send the wakeup signal to a thread */
static int send_thread_wakeup( struct thread *thread, client_ptr_t cookie, int signaled )
{
    struct wake_up_reply reply;
    int ret;

    /* check if we're waking current suspend wait */
    if (thread->context && thread->suspend_cookie == cookie
        && signaled != STATUS_KERNEL_APC && signaled != STATUS_USER_APC)
    {
        if (!thread->context->regs[CTX_NATIVE].flags && !thread->context->regs[CTX_WOW].flags)
        {
            release_object( thread->context );
            thread->context = NULL;
        }
        else signaled = STATUS_KERNEL_APC; /* signal a fake APC so that client calls select to get a new context */
    }

    memset( &reply, 0, sizeof(reply) );
    reply.cookie   = cookie;
    reply.signaled = signaled;
    if ((ret = write( get_unix_fd( thread->wait_fd ), &reply, sizeof(reply) )) == sizeof(reply))
        return 0;
    if (ret >= 0)
        fatal_protocol_error( thread, "partial wakeup write %d\n", ret );
    else if (errno == EPIPE)
        kill_thread( thread, 0 );  /* normal death */
    else
        fatal_protocol_error( thread, "write: %s\n", strerror( errno ));
    return -1;
}

/* attempt to wake up a thread */
/* return >0 if OK, 0 if the wait condition is still not satisfied and -1 on error */
int wake_thread( struct thread *thread )
{
    int signaled, count;
    client_ptr_t cookie;

    for (count = 0; thread->wait; count++)
    {
        if ((signaled = check_wait( thread )) == -1) break;

        cookie = thread->wait->cookie;
        signaled = end_wait( thread, signaled );
        if (debug_level) fprintf( stderr, "%04x: *wakeup* signaled=%d\n", thread->id, signaled );
        if (cookie && send_thread_wakeup( thread, cookie, signaled ) == -1) /* error */
        {
            if (!count) count = -1;
            break;
        }
    }
    return count;
}

/* attempt to wake up a thread from a wait queue entry, assuming that it is signaled */
int wake_thread_queue_entry( struct wait_queue_entry *entry )
{
    struct thread_wait *wait = entry->wait;
    struct thread *thread = wait->thread;
    int signaled;
    client_ptr_t cookie;

    if (thread->wait != wait) return 0;  /* not the current wait */
    if (is_thread_suspended( thread )) return 0;  /* cannot acquire locks */

    assert( wait->select != SELECT_WAIT_ALL );

    cookie = wait->cookie;
    signaled = end_wait( thread, entry - wait->queues );
    if (debug_level) fprintf( stderr, "%04x: *wakeup* signaled=%d\n", thread->id, signaled );

    if (!cookie || send_thread_wakeup( thread, cookie, signaled ) != -1)
        wake_thread( thread );  /* check other waits too */

    return 1;
}

/* thread wait timeout */
static void thread_timeout( void *ptr )
{
    struct thread_wait *wait = ptr;
    struct thread *thread = wait->thread;
    client_ptr_t cookie = wait->cookie;

    wait->user = NULL;
    if (thread->wait != wait) return; /* not the top-level wait, ignore it */
    if (is_thread_suspended( thread )) return;  /* suspended, ignore it */
    /* WineExplorer X1: a remote wait call is cancelled first; session 0's answer ends the wait */
    if (wait->x_holder && !x_wait_decided( wait->queues[0].obj, STATUS_TIMEOUT )) return;

    if (debug_level) fprintf( stderr, "%04x: *wakeup* signaled=TIMEOUT\n", thread->id );
    end_wait( thread, STATUS_TIMEOUT );

    assert( cookie );
    if (send_thread_wakeup( thread, cookie, STATUS_TIMEOUT ) == -1) return;
    /* check if other objects have become signaled in the meantime */
    wake_thread( thread );
}

/* try signaling an event flag, a semaphore or a mutex */
static int signal_object( obj_handle_t handle )
{
    struct object *obj;
    int ret = 0;

    obj = get_handle_obj( current->process, handle, 0, NULL );
    if (obj)
    {
        if (obj->ops->signal) ret = obj->ops->signal( obj, get_handle_access( current->process, handle ), -1 );
        else set_error( STATUS_OBJECT_TYPE_MISMATCH );
        release_object( obj );
    }
    return ret;
}

/* select on a list of handles */
static int select_on( const union select_op *select_op, data_size_t op_size, client_ptr_t cookie,
                      int flags, abstime_t when )
{
    int ret;
    unsigned int count;
    struct object *object;

    switch (select_op->op)
    {
    case SELECT_NONE:
        if (!wait_on( select_op, 0, NULL, flags, when )) return 1;
        break;

    case SELECT_WAIT:
    case SELECT_WAIT_ALL:
        count = (op_size - offsetof( union select_op, wait.handles )) / sizeof(select_op->wait.handles[0]);
        if (op_size < offsetof( union select_op, wait.handles ) || count > MAXIMUM_WAIT_OBJECTS)
        {
            set_error( STATUS_INVALID_PARAMETER );
            return 1;
        }
        if (!wait_on_handles( select_op, count, select_op->wait.handles, flags, when ))
            return 1;
        break;

    case SELECT_SIGNAL_AND_WAIT:
        if (!wait_on_handles( select_op, 1, &select_op->signal_and_wait.wait, flags, when ))
            return 1;
        if (select_op->signal_and_wait.signal)
        {
            if (!signal_object( select_op->signal_and_wait.signal ))
            {
                end_wait( current, get_error() );
                return 1;
            }
            /* check if we woke ourselves up */
            if (!current->wait) return 1;
        }
        break;

    case SELECT_KEYED_EVENT_WAIT:
    case SELECT_KEYED_EVENT_RELEASE:
        object = (struct object *)get_keyed_event_obj( current->process, select_op->keyed_event.handle,
                         select_op->op == SELECT_KEYED_EVENT_WAIT ? KEYEDEVENT_WAIT : KEYEDEVENT_WAKE );
        if (!object) return 1;
        ret = wait_on( select_op, 1, &object, flags, when );
        release_object( object );
        if (!ret) return 1;
        current->wait->key = select_op->keyed_event.key;
        break;

    default:
        set_error( STATUS_INVALID_PARAMETER );
        return 1;
    }

    if ((ret = check_wait( current )) != -1)
    {
        /* condition is already satisfied */
        set_error( end_wait( current, ret ));
        return 1;
    }

    /* now we need to wait */
    if (current->wait->when != TIMEOUT_INFINITE)
    {
        if (!(current->wait->user = add_timeout_user( abstime_to_timeout(current->wait->when),
                                                      thread_timeout, current->wait )))
        {
            end_wait( current, get_error() );
            return 1;
        }
    }
    current->wait->cookie = cookie;
    set_error( STATUS_PENDING );
    return 0;
}

/* check if an object is signaled for wait completion packets */
int is_obj_signaled( struct object *obj )
{
    struct object *sync;
    int signaled;

    sync = get_obj_sync( obj );
    signaled = sync->ops->signaled( sync, NULL );
    if (signaled)
        sync->ops->satisfied( sync, NULL );
    release_object( sync );
    return signaled;
}

/* WineExplorer X1: waits whose waiter is in another server (server/xsync.c). Such a wait has no thread,
 * no timeout and no APCs: the waiter's own server keeps those and cancels the wait. It uses the same
 * check_wait_objects() and finish_wait() as a thread's wait, so a remote waiter is one more waiter in
 * the objects' queues: wait-all, one winner per wait-any, PulseEvent and abandonment stay Wine's own. */

/* start a remote wait; returns its final status if it is satisfied at once or fails (the wait is then
 * gone), or STATUS_PENDING with *ret set, and done() is called once when it is satisfied later */
unsigned int remote_wait_start( struct object *objects[], unsigned int count, int wait_all,
                                const struct remote_owner *owner, remote_wait_done_fn done, void *ctx,
                                struct thread_wait **ret )
{
    struct thread_wait *wait;
    struct wait_queue_entry *entry;
    unsigned int i;
    int status;

    *ret = NULL;
    /* in-process syncs are signaled without wake_up(), so a remote waiter would never see them */
    if (get_inproc_device_fd() >= 0) return STATUS_NOT_SUPPORTED;
    if (!count || count > MAXIMUM_WAIT_OBJECTS) return STATUS_INVALID_PARAMETER;
    /* only these types' callbacks know a waiter without a thread; others would dereference it */
    for (i = 0; i < count; i++)
    {
        const struct type_descr *type = objects[i]->ops->type;
        if (type != &event_type && type != &mutex_type && type != &semaphore_type)
            return STATUS_OBJECT_TYPE_MISMATCH;
    }
    if (!(wait = mem_alloc( FIELD_OFFSET(struct thread_wait, queues[count]) ))) return STATUS_NO_MEMORY;
    memset( wait, 0, FIELD_OFFSET(struct thread_wait, queues) );
    wait->select      = wait_all ? SELECT_WAIT_ALL : SELECT_WAIT;
    wait->when        = TIMEOUT_INFINITE;
    wait->remote      = *owner;
    wait->remote_done = done;
    wait->remote_ctx  = ctx;

    for (i = 0, entry = wait->queues; i < count; i++, entry++)
    {
        entry->wait = wait;
        if (!object_sync_add_queue( objects[i], entry )) return finish_wait( wait, get_error() );
        entry->obj = grab_object( objects[i] );
        wait->count = i + 1;
    }

    if ((status = check_wait_objects( wait )) != -1) return finish_wait( wait, status );
    *ret = wait;
    return STATUS_PENDING;
}

static int in_remote_done;  /* inside a done() callback, see thread.h */

/* withdraw a remote wait that has not been satisfied (its done() was not called) */
void remote_wait_cancel( struct thread_wait *wait )
{
    assert( !wait->thread );
    assert( !in_remote_done );
    finish_wait( wait, STATUS_CANCELLED );
}

/* attempt to satisfy a remote wait; same return values as wake_thread() */
static int wake_remote_wait( struct thread_wait *wait )
{
    remote_wait_done_fn done = wait->remote_done;
    void *ctx = wait->remote_ctx;
    int status;

    if ((status = check_wait_objects( wait )) == -1) return 0;
    status = finish_wait( wait, status );
    /* called from wake_up()'s walk of an object's queue: done() only records the status (thread.h) */
    in_remote_done = 1;
    done( ctx, status );
    in_remote_done = 0;
    return 1;
}

/* attempt to wake threads sleeping on the object wait queue */
void wake_up( struct object *obj, int max )
{
    struct list *ptr;
    int ret;

    LIST_FOR_EACH( ptr, &obj->wait_queue )
    {
        struct wait_queue_entry *entry = LIST_ENTRY( ptr, struct wait_queue_entry, entry );
        struct thread *thread = get_wait_queue_thread( entry );
        if (!(ret = thread ? wake_thread( thread ) : wake_remote_wait( entry->wait ))) continue;
        if (ret > 0 && max && !--max) break;
        /* restart at the head of the list since a wake up can change the object wait queue */
        ptr = &obj->wait_queue;
    }

    wake_up_completion_packets( obj );
}

/* return the apc queue to use for a given apc type */
static inline struct list *get_apc_queue( struct thread *thread, enum apc_type type )
{
    switch(type)
    {
    case APC_NONE:
        return NULL;
    case APC_USER:
        return &thread->user_apc;
    default:
        return &thread->system_apc;
    }
}

/* check if thread is currently waiting for a (system) apc */
static inline int is_in_apc_wait( struct thread *thread )
{
    return (is_thread_suspended( thread ) || (thread->wait && (thread->wait->flags & SELECT_INTERRUPTIBLE)));
}

/* queue an existing APC to a given thread */
static int queue_apc( struct process *process, struct thread *thread, struct thread_apc *apc )
{
    struct list *queue;

    if (thread && thread->state == TERMINATED && process)
        thread = NULL;

    if (!thread)  /* find a suitable thread inside the process */
    {
        struct thread *candidate;

        /* first try to find a waiting thread */
        LIST_FOR_EACH_ENTRY( candidate, &process->thread_list, struct thread, proc_entry )
        {
            if (candidate->state == TERMINATED) continue;
            if (is_in_apc_wait( candidate ))
            {
                thread = candidate;
                break;
            }
        }
        if (!thread)
        {
            /* then use the first one that accepts a signal */
            LIST_FOR_EACH_ENTRY( candidate, &process->thread_list, struct thread, proc_entry )
            {
                if (send_thread_signal( candidate, SIGUSR1 ))
                {
                    thread = candidate;
                    break;
                }
            }
        }
        if (!thread) return 0;  /* nothing found */
        if (!(queue = get_apc_queue( thread, apc->call.type ))) return 1;
    }
    else
    {
        if (thread->state == TERMINATED) return 0;
        if (!(queue = get_apc_queue( thread, apc->call.type ))) return 1;
        /* send signal for system APCs if needed */
        if (queue == &thread->system_apc && list_empty( queue ) && !is_in_apc_wait( thread ))
        {
            if (!send_thread_signal( thread, SIGUSR1 )) return 0;
        }
        /* cancel a possible previous APC with the same owner */
        if (apc->owner) thread_cancel_apc( thread, apc->owner, apc->call.type );
    }

    grab_object( apc );
    list_add_tail( queue, &apc->entry );
    if (!list_prev( queue, &apc->entry ))  /* first one */
    {
        if (apc->call.type == APC_USER && thread->alert_sync)
            signal_inproc_sync( thread->alert_sync );
        wake_thread( thread );
    }

    return 1;
}

/* queue an async procedure call */
int thread_queue_apc( struct process *process, struct thread *thread, struct object *owner, const union apc_call *call_data )
{
    struct thread_apc *apc;
    int ret = 0;

    if ((apc = create_apc( owner, call_data )))
    {
        ret = queue_apc( process, thread, apc );
        release_object( apc );
    }
    return ret;
}

/* cancel the async procedure call owned by a specific object */
void thread_cancel_apc( struct thread *thread, struct object *owner, enum apc_type type )
{
    struct thread_apc *apc;
    struct list *queue = get_apc_queue( thread, type );

    LIST_FOR_EACH_ENTRY( apc, queue, struct thread_apc, entry )
    {
        if (apc->owner != owner) continue;
        list_remove( &apc->entry );
        apc->executed = 1;
        signal_sync( apc->sync );
        release_object( apc );
        if (list_empty( &thread->user_apc ) && thread->alert_sync)
            reset_inproc_sync( thread->alert_sync );
        return;
    }
}

/* remove the head apc from the queue; the returned object must be released by the caller */
static struct thread_apc *thread_dequeue_apc( struct thread *thread, int system )
{
    struct thread_apc *apc = NULL;
    struct list *ptr = list_head( system ? &thread->system_apc : &thread->user_apc );

    if (ptr)
    {
        apc = LIST_ENTRY( ptr, struct thread_apc, entry );
        list_remove( ptr );
        if (list_empty( &thread->user_apc ) && thread->alert_sync)
            reset_inproc_sync( thread->alert_sync );
    }
    return apc;
}

/* clear an APC queue, cancelling all the APCs on it */
static void clear_apc_queue( struct list *queue )
{
    struct list *ptr;

    while ((ptr = list_head( queue )))
    {
        struct thread_apc *apc = LIST_ENTRY( ptr, struct thread_apc, entry );
        list_remove( &apc->entry );
        apc->executed = 1;
        signal_sync( apc->sync );
        release_object( apc );
    }
}

/* add an fd to the inflight list */
/* return list index, or -1 on error */
int thread_add_inflight_fd( struct thread *thread, int client, int server )
{
    int i;

    if (server == -1) return -1;
    if (client == -1)
    {
        close( server );
        return -1;
    }

    /* first check if we already have an entry for this fd */
    for (i = 0; i < MAX_INFLIGHT_FDS; i++)
        if (thread->inflight[i].client == client)
        {
            close( thread->inflight[i].server );
            thread->inflight[i].server = server;
            return i;
        }

    /* now find a free spot to store it */
    for (i = 0; i < MAX_INFLIGHT_FDS; i++)
        if (thread->inflight[i].client == -1)
        {
            thread->inflight[i].client = client;
            thread->inflight[i].server = server;
            return i;
        }

    close( server );
    return -1;
}

/* get an inflight fd and purge it from the list */
/* the fd must be closed when no longer used */
int thread_get_inflight_fd( struct thread *thread, int client )
{
    int i, ret;

    if (client == -1) return -1;

    do
    {
        for (i = 0; i < MAX_INFLIGHT_FDS; i++)
        {
            if (thread->inflight[i].client == client)
            {
                ret = thread->inflight[i].server;
                thread->inflight[i].server = thread->inflight[i].client = -1;
                clear_error();
                return ret;
            }
        }
    } while (!receive_fd( thread->process ));  /* in case it is still in the socket buffer */
    return -1;
}

static void notify_session_exec_state( unsigned int session_id, int one_shot );

/* kill a thread on the spot */
void kill_thread( struct thread *thread, int violent_death )
{
    unsigned int had_exec;
    if (thread->state == TERMINATED) return;  /* already killed */
    thread->state = TERMINATED;
    had_exec = thread->exec_state & (ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED | ES_AWAYMODE_REQUIRED);
    thread->exec_state = ES_CONTINUOUS;
    thread->exit_time = current_time;
    if (current == thread) current = NULL;
    if (had_exec && thread->process)
        notify_session_exec_state( thread->process->session_id, 0 );
    if (debug_level)
        fprintf( stderr,"%04x: *killed* exit_code=%d\n",
                 thread->id, thread->exit_code );
    if (thread->wait)
    {
        while (thread->wait) end_wait( thread, STATUS_THREAD_IS_TERMINATING );
        send_thread_wakeup( thread, 0, thread->exit_code );
        /* if it is waiting on the socket, we don't need to send a SIGQUIT */
        violent_death = 0;
    }
    kill_console_processes( thread, 0 );
    abandon_mutexes( thread );
    if (session0_client || session0_server) x_thread_end( thread );  /* WineExplorer X1: its remote waits and mutexes */
    signal_sync( thread->sync );
    if (violent_death) send_thread_signal( thread, SIGQUIT );
    cleanup_thread( thread );
    remove_process_thread( thread->process, thread );
    release_object( thread );
}

/* copy parts of a context structure */
static void copy_context( struct context_data *to, const struct context_data *from, unsigned int flags )
{
    assert( to->machine == from->machine );
    if (flags & SERVER_CTX_CONTROL) to->ctl = from->ctl;
    if (flags & SERVER_CTX_INTEGER) to->integer = from->integer;
    if (flags & SERVER_CTX_SEGMENTS) to->seg = from->seg;
    if (flags & SERVER_CTX_FLOATING_POINT) to->fp = from->fp;
    if (flags & SERVER_CTX_DEBUG_REGISTERS) to->debug = from->debug;
    if (flags & SERVER_CTX_EXTENDED_REGISTERS) to->ext = from->ext;
    if (flags & SERVER_CTX_VECTOR_REGISTERS) to->vector = from->vector;
    if (flags & SERVER_CTX_EXEC_SPACE) to->exec_space = from->exec_space;
    if (flags & SERVER_CTX_TLS) to->tls = from->tls;
}

/* gets the current impersonation token */
struct token *thread_get_impersonation_token( struct thread *thread )
{
    if (thread->token)
        return thread->token;
    else
        return thread->process->token;
}

/* create a new thread */
DECL_HANDLER(new_thread)
{
    struct thread *thread;
    struct process *process;
    struct object_params params;
    int request_fd = thread_get_inflight_fd( current, req->request_fd );

    if (!(process = get_process_from_handle( req->process, 0 )))
    {
        if (request_fd != -1) close( request_fd );
        return;
    }

    if (process != current->process)
    {
        if (request_fd != -1)  /* can't create a request fd in a different process */
        {
            close( request_fd );
            set_error( STATUS_INVALID_PARAMETER );
            goto done;
        }
        /* B245: creating the initial thread needs PROCESS_CREATE_THREAD on the handle, as on Windows, except for the
         * process's own creator (Windows creates that thread inside NtCreateUserProcess, whatever access the caller
         * asked for on the process). Checked before anything else about the target. */
        if (process->initial_creator != current->process &&
            !(get_handle_access( current->process, req->process ) & PROCESS_CREATE_THREAD))
        {
            set_error( STATUS_ACCESS_DENIED );
            goto done;
        }
        if (process->running_threads)  /* only the initial thread can be created in another process */
        {
            set_error( STATUS_ACCESS_DENIED );
            goto done;
        }
        /* B238: only its creator creates a protected process's initial thread (the handle it holds
         * lacks PROCESS_CREATE_THREAD, and nobody else may start code in it) */
        if (process->protection && process->pp_creator != current->process)
        {
            set_error( STATUS_ACCESS_DENIED );
            goto done;
        }
        /* a process whose last thread has exited is gone (process_killed closed its handle table, views and
         * desktop) though it is not marked terminating: a thread created in it took the server down */
        if (process->end_time)
        {
            set_error( STATUS_PROCESS_IS_TERMINATING );
            goto done;
        }
    }
    else if (request_fd == -1 || fcntl( request_fd, F_SETFL, O_NONBLOCK ) == -1)
    {
        if (request_fd != -1) close( request_fd );
        set_error( STATUS_INVALID_HANDLE );
        goto done;
    }
    else if (!(get_handle_access( current->process, req->process ) & PROCESS_CREATE_THREAD))
    {
        close( request_fd );
        set_error( STATUS_ACCESS_DENIED );
        goto done;
    }

    if (!get_req_object_attributes( &params ))
    {
        close( request_fd );
        goto done;
    }
    if (params.root) release_object( params.root );  /* unused */

    if ((thread = create_thread( request_fd, process, params.sd )))
    {
        thread->system_regs = current->system_regs;
        if (req->flags & THREAD_CREATE_FLAGS_CREATE_SUSPENDED) thread->suspend++;
        thread->is_system = req->is_system;
        thread->dbg_hidden = !!(req->flags & THREAD_CREATE_FLAGS_HIDE_FROM_DEBUGGER);
        thread->bypass_proc_suspend = !!(req->flags & THREAD_CREATE_FLAGS_BYPASS_PROCESS_FREEZE);
        add_process_thread( process, thread );
        if (process->initial_creator)  /* B245: the creator's exception ends with the initial thread */
        {
            release_object( process->initial_creator );
            process->initial_creator = NULL;
        }
        /* S14b: a later suspend cannot recreate this proof. A second thread
         * also permanently disqualifies a pre-entry commit. */
        process->e1s_profile_unstarted = !process->e1s_profile_thread_seen && process->startup_state == STARTUP_IN_PROGRESS &&
            process->running_threads == 1 && !!(req->flags & THREAD_CREATE_FLAGS_CREATE_SUSPENDED);
        process->e1s_profile_thread_seen = 1;
        reply->tid = get_thread_id( thread );
        /* B238: the creator of a protected process gets the allowed set on its first thread, within the creation mask */
        if ((reply->handle = alloc_handle_no_access_check( current->process, thread,
                                                           protection_creator_access( &thread->obj, req->access,
                                                                                      current->process ),
                                                           params.attr )))
        {
            /* thread object will be released when the thread gets killed */
            goto done;
        }
        kill_thread( thread, 1 );
    }
done:
    release_object( process );
}

static int init_thread( struct thread *thread, int reply_fd, int wait_fd )
{
    if ((reply_fd = thread_get_inflight_fd( thread, reply_fd )) == -1)
    {
        set_error( STATUS_TOO_MANY_OPENED_FILES );
        return 0;
    }
    if ((wait_fd = thread_get_inflight_fd( thread, wait_fd )) == -1)
    {
        set_error( STATUS_TOO_MANY_OPENED_FILES );
        goto error;
    }

    if (thread->reply_fd)  /* already initialised */
    {
        set_error( STATUS_INVALID_PARAMETER );
        goto error;
    }

    if (fcntl( reply_fd, F_SETFL, O_NONBLOCK ) == -1) goto error;

    thread->reply_fd = create_anonymous_fd( &thread_fd_ops, reply_fd, &thread->obj, 0 );
    thread->wait_fd  = create_anonymous_fd( &thread_fd_ops, wait_fd, &thread->obj, 0 );
    return thread->reply_fd && thread->wait_fd;

 error:
    if (reply_fd != -1) close( reply_fd );
    if (wait_fd != -1) close( wait_fd );
    return 0;
}

/* initialize the first thread of a new process */
DECL_HANDLER(init_first_thread)
{
    struct process *process = current->process;
    int fd;

    process->page_size = req->page_size;
    if (!init_thread( current, req->reply_fd, req->wait_fd )) return;

    if (process->wex_registry_client)
    {
        /* system tier: no Unix pid (session 0 never signals or traces a registry client), no affinity and
         * no debug level from the client */
        reply->pid          = get_process_id( process );
        reply->tid          = get_thread_id( current );
        reply->session_id   = process->session_id;
        reply->server_start = server_start_time;
        set_reply_data( supported_machines,
                        min( supported_machines_count * sizeof(unsigned short), get_reply_max_size() ));
        return;
    }

    current->unix_pid = process->unix_pid = req->unix_pid;
    current->unix_tid = req->unix_tid;

    if (!process->parent_id)
        process->affinity = current->affinity = get_thread_affinity( current );
    else
        set_thread_affinity( current, current->affinity );

    set_thread_base_priority( current, current->base_priority );

    debug_level = max( debug_level, req->debug_level );

    reply->pid          = get_process_id( process );
    reply->tid          = get_thread_id( current );
    reply->session_id   = process->session_id;
    reply->info_size    = get_process_startup_info_size( process );
    reply->server_start = server_start_time;
    reply->protection   = process->protection;  /* B238: for the PEB */
    set_reply_data( supported_machines,
                    min( supported_machines_count * sizeof(unsigned short), get_reply_max_size() ));

    if ((fd = get_inproc_device_fd()) >= 0)
    {
        reply->inproc_device = get_process_id( process ) | 1;
        send_client_fd( process, fd, reply->inproc_device );
    }
}

/* initialize a new thread */
DECL_HANDLER(init_thread)
{
    if (!init_thread( current, req->reply_fd, req->wait_fd )) return;

    if (!is_valid_address(req->teb))
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }

    current->unix_pid = current->process->unix_pid;
    current->unix_tid = req->unix_tid;
    current->teb      = req->teb;
    current->entry_point = req->entry;

    init_thread_context( current );
    if (!current->is_system) generate_debug_event( current, DbgCreateThreadStateChange, &req->entry );
    set_thread_base_priority( current, current->base_priority );
    set_thread_affinity( current, current->affinity );

    reply->suspend = (is_thread_suspended( current ) || current->context != NULL);
}

/* terminate a thread */
DECL_HANDLER(terminate_thread)
{
    struct thread *thread;

    if ((thread = get_thread_from_handle( req->handle, THREAD_TERMINATE )))
    {
        thread->exit_code = req->exit_code;
        if (thread != current) kill_thread( thread, 1 );
        else reply->self = 1;
        cancel_terminating_thread_asyncs( thread );
        release_object( thread );
    }
}

/* open a handle to a thread */
DECL_HANDLER(open_thread)
{
    struct thread *thread = get_thread_from_id( req->tid );

    reply->handle = 0;
    if (thread)
    {
        reply->handle = alloc_handle( current->process, thread, req->access, req->attributes );
        release_object( thread );
    }
}

/* fetch information about a thread */
DECL_HANDLER(get_thread_info)
{
    struct thread *thread;
    unsigned int access = req->access & (THREAD_QUERY_INFORMATION | THREAD_QUERY_LIMITED_INFORMATION);

    if (!access) access = THREAD_QUERY_LIMITED_INFORMATION;
    thread = get_thread_from_handle( req->handle, access );
    if (thread)
    {
        reply->pid            = get_process_id( thread->process );
        reply->tid            = get_thread_id( thread );
        reply->teb            = thread->teb;
        reply->entry_point    = thread->entry_point;
        reply->exit_code      = (thread->state == TERMINATED) ? thread->exit_code : STATUS_PENDING;
        reply->priority       = get_effective_thread_priority( thread );
        reply->base_priority  = thread->base_priority;
        reply->affinity       = thread->affinity;
        reply->suspend_count  = thread->suspend;
        reply->desc_len       = thread->desc_len;
        reply->flags          = 0;
        if (thread->dbg_hidden)
            reply->flags |= GET_THREAD_INFO_FLAG_DBG_HIDDEN;
        if (thread->state == TERMINATED)
            reply->flags |= GET_THREAD_INFO_FLAG_TERMINATED;
        if (thread->process->user_threads == 1)
            reply->flags |= GET_THREAD_INFO_FLAG_LAST;
        if (thread->disable_boost)
            reply->flags |= GET_THREAD_INFO_FLAG_DISABLE_BOOST;

        if (thread->desc && get_reply_max_size())
        {
            if (thread->desc_len <= get_reply_max_size())
                set_reply_data( thread->desc, thread->desc_len );
            else
                set_error( STATUS_BUFFER_TOO_SMALL );
        }

        release_object( thread );
    }
}

/* fetch page priority of a thread */
DECL_HANDLER(get_thread_page_priority)
{
    struct thread *thread = get_thread_from_handle( req->handle, THREAD_QUERY_LIMITED_INFORMATION );
    if (thread)
    {
        reply->page_priority = thread->page_priority;
        release_object( thread );
    }
}

/* set page priority of a thread */
DECL_HANDLER(set_thread_page_priority)
{
    struct thread *thread;

    if (req->page_priority < 0 || req->page_priority > 5)
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }

    if ((thread = get_thread_from_handle( req->handle, THREAD_SET_LIMITED_INFORMATION )))
    {
        thread->page_priority = req->page_priority;
        release_object( thread );
    }
}

DECL_HANDLER(get_thread_io_priority)
{
    struct thread *thread = get_thread_from_handle( req->handle, THREAD_QUERY_LIMITED_INFORMATION );

    if (thread)
    {
        reply->io_priority = thread->io_priority;
        release_object( thread );
    }
}

DECL_HANDLER(set_thread_io_priority)
{
    struct thread *thread;
    struct token *token = current->token ? current->token : current->process->token;

    if (req->io_priority > 3)
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }
    if (!(thread = get_thread_from_handle( req->handle, THREAD_SET_INFORMATION ))) return;
    if (req->io_priority == 3 && !token_has_privilege( token, SeIncreaseBasePriorityPrivilege ))
        set_error( STATUS_PRIVILEGE_NOT_HELD );
    else
        thread->io_priority = req->io_priority;
    release_object( thread );
}

/* fetch information about thread times */
DECL_HANDLER(get_thread_times)
{
    struct thread *thread;

    if ((thread = get_thread_from_handle( req->handle, THREAD_QUERY_LIMITED_INFORMATION )))
    {
        reply->creation_time  = thread->creation_time;
        reply->exit_time      = thread->exit_time;
        reply->unix_pid       = thread->unix_pid;
        reply->unix_tid       = thread->unix_tid;

        release_object( thread );
    }
}

/* set information about a thread */
DECL_HANDLER(set_thread_info)
{
    struct thread *thread;
    unsigned int access = (req->mask == SET_THREAD_INFO_DESCRIPTION) ? THREAD_SET_LIMITED_INFORMATION
                                                                     : THREAD_SET_INFORMATION;

    if ((thread = get_thread_from_handle( req->handle, access )))
    {
        set_thread_info( thread, req );
        release_object( thread );
    }
}

/* suspend a thread */
DECL_HANDLER(suspend_thread)
{
    struct thread *thread;

    if ((thread = get_thread_from_handle( req->handle, THREAD_SUSPEND_RESUME )))
    {
        if (thread->state == TERMINATED) set_error( STATUS_ACCESS_DENIED );
        else reply->count = suspend_thread( thread );
        release_object( thread );
    }
}

/* resume a thread */
DECL_HANDLER(resume_thread)
{
    struct thread *thread;
    unsigned int prev;

    /* WineExplorer B216 step 2: the thread stand-in of a launch in a linked session (session 0) */
    if (x_remote_thread_resume( req->handle, &prev ))
    {
        if (!get_error()) reply->count = prev;
        return;
    }
    /* B238: like Windows, THREAD_RESUME alone is enough to resume (the right a protected
     * process's creator and other non-dominating holders get instead of THREAD_SUSPEND_RESUME) */
    if (!(thread = get_thread_from_handle( req->handle, THREAD_SUSPEND_RESUME )))
    {
        clear_error();
        thread = get_thread_from_handle( req->handle, THREAD_RESUME );
    }
    if (thread)
    {
        reply->count = resume_thread( thread );
        release_object( thread );
    }
}

/* select on a handle list */
DECL_HANDLER(select)
{
    union select_op select_op;
    data_size_t op_size, ctx_size;
    struct context *ctx;
    struct thread_apc *apc;
    const union apc_result *result = get_req_data();
    unsigned int ctx_count;

    if (get_req_data_size() < sizeof(*result)) goto invalid_param;
    if (get_req_data_size() - sizeof(*result) < req->size) goto invalid_param;
    if (req->size & 3) goto invalid_param;
    ctx_size = get_req_data_size() - sizeof(*result) - req->size;
    ctx_count = ctx_size / sizeof(struct context_data);
    if (ctx_count * sizeof(struct context_data) != ctx_size) goto invalid_param;
    if (ctx_count > 1 + (current->process->machine != native_machine)) goto invalid_param;

    if (ctx_count)
    {
        const struct context_data *native_context = (const struct context_data *)((const char *)(result + 1) + req->size);
        const struct context_data *wow_context = (ctx_count > 1) ? native_context + 1 : NULL;

        if (native_context->machine == native_machine)
        {
            if (wow_context && wow_context->machine != current->process->machine) goto invalid_param;
        }
        else if (native_context->machine == current->process->machine)
        {
            if (wow_context) goto invalid_param;
            wow_context = native_context;
            native_context = NULL;
        }
        else goto invalid_param;

        if ((ctx = current->context))
        {
            if (ctx->status != STATUS_PENDING) goto invalid_param;
            /* if context was modified in pending state, discard irrelevant changes */
            if (wow_context) ctx->regs[CTX_NATIVE].flags &= ~ctx->regs[CTX_WOW].flags;
            else ctx->regs[CTX_WOW].flags = ctx->regs[CTX_WOW].machine = 0;
        }
        else if (!(current->context = create_thread_context( current ))) return;

        ctx = current->context;
        if (native_context)
        {
            copy_context( &ctx->regs[CTX_NATIVE], native_context,
                          native_context->flags & ~(ctx->regs[CTX_NATIVE].flags | system_flags) );
        }
        if (wow_context)
        {
            ctx->regs[CTX_WOW].machine = current->process->machine;
            copy_context( &ctx->regs[CTX_WOW], wow_context, wow_context->flags & ~ctx->regs[CTX_WOW].flags );
        }
        ctx->status = STATUS_SUCCESS;
        ctx->cooperative = 0;
        current->suspend_cookie = req->cookie;
        signal_sync( ctx->sync );
    }

    if (!req->cookie) goto invalid_param;

    op_size = min( req->size, sizeof(select_op) );
    memset( &select_op, 0, sizeof(select_op) );
    memcpy( &select_op, result + 1, op_size );

    /* first store results of previous apc */
    if (req->prev_apc)
    {
        if (!(apc = (struct thread_apc *)get_handle_obj( current->process, req->prev_apc,
                                                         0, &thread_apc_ops ))) return;
        apc->result = *result;
        apc->executed = 1;
        if (apc->result.type == APC_CREATE_THREAD)  /* transfer the handle to the caller process */
        {
            obj_handle_t handle = duplicate_handle( current->process, apc->result.create_thread.handle,
                                                    apc->caller->process, 0, 0, DUPLICATE_SAME_ACCESS );
            close_handle( current->process, apc->result.create_thread.handle );
            apc->result.create_thread.handle = handle;
            clear_error();  /* ignore errors from the above calls */
        }
        signal_sync( apc->sync );
        close_handle( current->process, req->prev_apc );
        release_object( apc );
    }

    reply->signaled = select_on( &select_op, op_size, req->cookie, req->flags, req->timeout );

    if (get_error() == STATUS_USER_APC && get_reply_max_size() >= sizeof(union apc_call))
    {
        apc = thread_dequeue_apc( current, 0 );
        set_reply_data( &apc->call, sizeof(apc->call) );
        release_object( apc );
    }
    else if (get_error() == STATUS_KERNEL_APC && get_reply_max_size() >= sizeof(union apc_call))
    {
        apc = thread_dequeue_apc( current, 1 );
        /* B430: the system APC of a waiting thread is the server's own object; at Identification level it would be lost */
        if ((reply->apc_handle = alloc_handle_no_access_check( current->process, apc, SYNCHRONIZE, 0 )))
        {
            set_reply_data( &apc->call, sizeof(apc->call) );
        }
        else
        {
            apc->executed = 1;
            signal_sync( apc->sync );
        }
        release_object( apc );
    }
    else if (reply->signaled && get_reply_max_size() >= sizeof(union apc_call) + sizeof(struct context_data) &&
             current->context && current->suspend_cookie == req->cookie)
    {
        ctx = current->context;
        if (ctx->regs[CTX_NATIVE].flags || ctx->regs[CTX_WOW].flags)
        {
            union apc_call *data;
            data_size_t size = sizeof(*data) + (ctx->regs[CTX_WOW].flags ? 2 : 1) * sizeof(struct context_data);
            unsigned int flags = system_flags & ctx->regs[CTX_NATIVE].flags;

            if (flags) set_thread_context( current, &ctx->regs[CTX_NATIVE], flags );
            size = min( size, get_reply_max_size() );
            if ((data = set_reply_data_size( size )))
            {
                memset( data, 0, sizeof(*data) );
                memcpy( data + 1, ctx->regs, size - sizeof(*data) );
            }
        }
        release_object( ctx );
        current->context = NULL;
    }
    return;

invalid_param:
    set_error( STATUS_INVALID_PARAMETER );
}

/* queue an APC for a thread or process */
DECL_HANDLER(queue_apc)
{
    struct thread *thread = NULL;
    struct process *process = NULL;
    struct thread_apc *apc;
    const union apc_call *call = get_req_data();

    if (get_req_data_size() < sizeof(*call)) call = NULL;

    if (!(apc = create_apc( NULL, call ))) return;

    switch (apc->call.type)
    {
    case APC_NONE:
    case APC_USER:
        if (req->reserve_handle &&
            !(apc->reserve = reserve_obj_associate_apc( current->process, req->reserve_handle, &apc->obj )))
        {
            release_object( apc );
            return;
        }
        if (!(thread = get_thread_from_handle( req->handle, THREAD_SET_CONTEXT ))) break;
        if (thread->is_system)
        {
            release_object( apc );
            release_object( thread );
            set_error( STATUS_ACCESS_DENIED );
            return;
        }
        if (call && call->user.flags & SERVER_USER_APC_SPECIAL && is_wow64_process( thread->process ))
        {
            release_object( apc );
            release_object( thread );
            set_error( STATUS_NOT_SUPPORTED );
            return;
        }
        break;
    case APC_VIRTUAL_ALLOC:
    case APC_VIRTUAL_ALLOC_EX:
    case APC_VIRTUAL_FREE:
    case APC_VIRTUAL_PROTECT:
    case APC_VIRTUAL_FLUSH:
    case APC_VIRTUAL_LOCK:
    case APC_VIRTUAL_UNLOCK:
    case APC_UNMAP_VIEW:
        process = get_process_from_handle( req->handle, PROCESS_VM_OPERATION );
        break;
    case APC_VIRTUAL_QUERY:
        /* MemoryBasicInformation: the limited query right is enough on Windows (measured on Windows 11) */
        process = get_process_from_handle( req->handle, PROCESS_QUERY_LIMITED_INFORMATION );
        break;
    case APC_MAP_VIEW:
    case APC_MAP_VIEW_EX:
        process = get_process_from_handle( req->handle, PROCESS_VM_OPERATION );
        if (process && process != current->process)
        {
            /* duplicate the handle into the target process */
            obj_handle_t handle = duplicate_handle( current->process, apc->call.map_view.handle,
                                                    process, 0, 0, DUPLICATE_SAME_ACCESS );
            if (handle) apc->call.map_view.handle = handle;
            else
            {
                release_object( process );
                process = NULL;
            }
        }
        break;
    case APC_CREATE_THREAD:
        process = get_process_from_handle( req->handle, PROCESS_CREATE_THREAD );
        break;
    case APC_DUP_HANDLE:
        process = get_process_from_handle( req->handle, PROCESS_DUP_HANDLE );
        if (process && process != current->process)
        {
            /* duplicate the destination process handle into the target process */
            obj_handle_t handle = duplicate_handle( current->process, apc->call.dup_handle.dst_process,
                                                    process, 0, 0, DUPLICATE_SAME_ACCESS );
            if (handle) apc->call.dup_handle.dst_process = handle;
            else
            {
                release_object( process );
                process = NULL;
            }
        }
        break;
    case APC_WEX_REGKEY:  /* WineExplorer: a registry key duplicated into the process (ntdll's wex_regkey.c) */
        process = get_process_from_handle( req->handle, PROCESS_DUP_HANDLE );
        if (process && process != current->process)
        {
            /* duplicate the record's section into the target process */
            obj_handle_t handle = duplicate_handle( current->process, apc->call.wex_regkey.section,
                                                    process, 0, 0, DUPLICATE_SAME_ACCESS );
            if (handle) apc->call.wex_regkey.section = handle;
            else
            {
                release_object( process );
                process = NULL;
            }
        }
        break;
    default:
        set_error( STATUS_INVALID_PARAMETER );
        break;
    }

    if (thread)
    {
        if (!queue_apc( NULL, thread, apc )) set_error( STATUS_UNSUCCESSFUL );
        release_object( thread );
    }
    else if (process)
    {
        reply->self = (process == current->process);
        if (!reply->self)
        {
            obj_handle_t handle = alloc_handle_no_access_check( current->process, apc, SYNCHRONIZE, 0 );  /* B430: the server's own wait object */
            if (handle)
            {
                if (queue_apc( process, NULL, apc ))
                {
                    apc->caller = (struct thread *)grab_object( current );
                    reply->handle = handle;
                }
                else
                {
                    close_handle( current->process, handle );
                    set_error( STATUS_PROCESS_IS_TERMINATING );
                }
            }
        }
        release_object( process );
    }

    release_object( apc );
}

/* Get the result of an APC call */
DECL_HANDLER(get_apc_result)
{
    struct thread_apc *apc;

    if (!(apc = (struct thread_apc *)get_handle_obj( current->process, req->handle,
                                                     0, &thread_apc_ops ))) return;

    if (apc->executed) reply->result = apc->result;
    else set_error( STATUS_PENDING );

    /* close the handle directly to avoid an extra round-trip */
    close_handle( current->process, req->handle );
    release_object( apc );
}

/* retrieve the current context of a thread */
DECL_HANDLER(get_thread_context)
{
    struct context *thread_context = NULL;
    struct thread *thread;
    struct context_data *context;

    if (get_reply_max_size() < 2 * sizeof(struct context_data))
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }

    if (req->context)
    {
        if (!(thread_context = (struct context *)get_handle_obj( current->process, req->context,
                                                                 0, &context_ops )))
            return;
        close_handle( current->process, req->context ); /* avoid extra server call */
    }
    else
    {
        if (!(thread = get_thread_from_handle( req->handle, THREAD_GET_CONTEXT ))) return;
        if (req->machine != native_machine && req->machine != thread->process->machine)
            set_error( STATUS_INVALID_PARAMETER );
        else if (thread->is_system)
            set_error( STATUS_ACCESS_DENIED );
        else if (thread->state != RUNNING)
            set_error( STATUS_UNSUCCESSFUL );
        else
        {
            reply->self = (thread == current);
            if (thread != current) stop_thread( thread );
            if (thread->context)
            {
                /* make sure that system regs are valid in thread context */
                if (thread->unix_tid != -1 && (system_flags & ~thread->context->regs[CTX_NATIVE].flags))
                    get_thread_context( thread, &thread->context->regs[CTX_NATIVE], system_flags );
                if (!get_error()) thread_context = (struct context *)grab_object( thread->context );
            }
            else if (!get_error() && (context = set_reply_data_size( sizeof(struct context_data) )))
            {
                assert( reply->self );
                memset( context, 0, sizeof(struct context_data) );
                context->machine = native_machine;
                if (system_flags) get_thread_context( thread, context, system_flags );
            }
        }
        release_object( thread );
        if (!thread_context) return;
    }

    if (!thread_context->status)
    {
        unsigned int native_flags = req->flags, wow_flags = 0;

        if (req->machine == thread_context->regs[CTX_WOW].machine)
        {
            native_flags = req->native_flags;
            wow_flags = req->flags & ~native_flags;
        }
        if ((context = set_reply_data_size( (!!native_flags + !!wow_flags) * sizeof(struct context_data) )))
        {
            if (native_flags)
            {
                memset( context, 0, sizeof(*context) );
                context->machine = thread_context->regs[CTX_NATIVE].machine;
                copy_context( context, &thread_context->regs[CTX_NATIVE], native_flags );
                context->flags = native_flags;
                context++;
            }
            if (wow_flags)
            {
                memset( context, 0, sizeof(*context) );
                context->machine = thread_context->regs[CTX_WOW].machine;
                copy_context( context, &thread_context->regs[CTX_WOW], wow_flags );
                context->flags = wow_flags;
            }
        }
    }
    else
    {
        set_error( thread_context->status );
        if (thread_context->status == STATUS_PENDING)
            reply->handle = alloc_handle_no_access_check( current->process, thread_context, SYNCHRONIZE, 0 );  /* B430: the server's own wait object */
    }

    release_object( thread_context );
}

/* set the current context of a thread */
DECL_HANDLER(set_thread_context)
{
    struct thread *thread;
    const struct context_data *contexts = get_req_data();
    unsigned int ctx_count = get_req_data_size() / sizeof(struct context_data);

    if (!ctx_count || ctx_count > 2 || ctx_count * sizeof(struct context_data) != get_req_data_size())
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }

    if (!(thread = get_thread_from_handle( req->handle, THREAD_SET_CONTEXT ))) return;
    reply->self = (thread == current);

    if (contexts[CTX_NATIVE].machine != native_machine ||
        (ctx_count == 2 && contexts[CTX_WOW].machine != thread->process->machine))
        set_error( STATUS_INVALID_PARAMETER );
    else if (thread->is_system)
        set_error( STATUS_ACCESS_DENIED );
    else if (thread->state == TERMINATED)
        set_error( STATUS_UNSUCCESSFUL );
    else
    {
        unsigned int flags = system_flags & contexts[CTX_NATIVE].flags;

        if (thread != current) stop_thread( thread );
        else if (flags) set_thread_context( thread, &contexts[CTX_NATIVE], flags );

        if (thread->context && !get_error())
        {
            /* If context is in a pending state, we don't know if we will use WoW or native
             * context, so store both and discard irrevelant one in select request. */
            const int is_pending = thread->context->status == STATUS_PENDING;
            unsigned int native_flags = contexts[CTX_NATIVE].flags & ~SERVER_CTX_EXEC_SPACE;

            if (ctx_count == 2 && (is_pending || thread->context->regs[CTX_WOW].machine))
            {
                struct context_data *ctx = &thread->context->regs[CTX_WOW];

                /* some regs are always set from the native context */
                flags = contexts[CTX_WOW].flags & ~(req->native_flags | SERVER_CTX_EXEC_SPACE);
                if (is_pending) ctx->machine = contexts[CTX_WOW].machine;
                else native_flags &= req->native_flags;

                copy_context( ctx, &contexts[CTX_WOW], flags );
                ctx->flags |= flags;
            }

            if (native_flags)
            {
                struct context_data *ctx = &thread->context->regs[CTX_NATIVE];
                copy_context( ctx, &contexts[CTX_NATIVE], native_flags );
                ctx->flags |= native_flags;
            }
        }
    }

    release_object( thread );
}

/* Iterate thread list for process. Use global thread list to also
 * return terminated but not yet destroyed threads. */
DECL_HANDLER(get_next_thread)
{
    struct thread *thread;
    struct process *process;
    struct list *ptr;

    if (req->flags > 1)
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }

    if (!(process = get_process_from_handle( req->process, PROCESS_QUERY_INFORMATION )))
        return;

    if (!req->last)
    {
        ptr = req->flags ? list_tail( &thread_list ) : list_head( &thread_list );
    }
    else if ((thread = get_thread_from_handle( req->last, 0 )))
    {
        ptr = req->flags ? list_prev( &thread_list, &thread->entry )
                         : list_next( &thread_list, &thread->entry );
        release_object( thread );
    }
    else
    {
        release_object( process );
        return;
    }

    while (ptr)
    {
        thread = LIST_ENTRY( ptr, struct thread, entry );
        if (thread->process == process && !thread->is_system &&
            (reply->handle = alloc_handle( current->process, thread, req->access, req->attributes )))
        {
            release_object( process );
            return;
        }
        ptr = req->flags ? list_prev( &thread_list, &thread->entry )
                         : list_next( &thread_list, &thread->entry );
    }
    set_error( STATUS_NO_MORE_ENTRIES );
    release_object( process );
}


/* Get the in-process synchronization fd for the current thread user APC alerts */
DECL_HANDLER(get_inproc_alert_fd)
{
    int fd;

    if ((fd = get_inproc_sync_fd( current->alert_sync )) < 0) set_error( STATUS_INVALID_PARAMETER );
    else
    {
        reply->handle = get_thread_id( current ) | 1; /* arbitrary token */
        send_client_fd( current->process, fd, reply->handle );
    }
}


/* WineExplorer: thread execution state and handle-scoped power requests */

#define ES_HELD_MASK  (ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED | ES_AWAYMODE_REQUIRED)
#define ES_VALID_MASK (ES_HELD_MASK | ES_CONTINUOUS)
#define WEX_POWER_REQUEST_COUNT 4

struct session_exec_seq
{
    struct list   entry;
    unsigned int  session_id;
    unsigned int  display_seq;
    unsigned int  system_seq;
    unsigned int  last_held;
    struct event *event;       /* auto-reset event signaled when held state changes or a one-shot arrives */
};

static struct list session_exec_seqs = LIST_INIT( session_exec_seqs );

static struct session_exec_seq *get_session_exec_seq( unsigned int session_id, int create )
{
    struct session_exec_seq *seq;

    LIST_FOR_EACH_ENTRY( seq, &session_exec_seqs, struct session_exec_seq, entry )
        if (seq->session_id == session_id) return seq;
    if (!create) return NULL;
    if (!(seq = mem_alloc( sizeof(*seq) ))) return NULL;
    seq->session_id = session_id;
    seq->display_seq = 0;
    seq->system_seq = 0;
    seq->last_held = 0;
    seq->event = NULL;
    list_add_tail( &session_exec_seqs, &seq->entry );
    return seq;
}

struct power_request
{
    struct object obj;
    struct list   entry;
    unsigned int  session_id;
    unsigned int  counts[WEX_POWER_REQUEST_COUNT];
};

static struct list power_request_list = LIST_INIT( power_request_list );

/* a request of a service, which runs in session 0, counts for every session of this server. The session 0 of an installed
 * computer has a server of its own; there the service "Power" (WineExplorer's wexpower) tells logind. */
static int exec_state_counts_for( unsigned int requester, unsigned int session_id )
{
    return !requester || requester == session_id;
}

static unsigned int compute_session_exec_state( unsigned int session_id )
{
    unsigned int state = 0;
    struct power_request *pr;
    struct thread *thread;

    LIST_FOR_EACH_ENTRY( thread, &thread_list, struct thread, entry )
    {
        if (thread->state == RUNNING && thread->process &&
            exec_state_counts_for( thread->process->session_id, session_id ))
            state |= thread->exec_state & ES_HELD_MASK;
    }
    LIST_FOR_EACH_ENTRY( pr, &power_request_list, struct power_request, entry )
    {
        if (!exec_state_counts_for( pr->session_id, session_id )) continue;
        if (pr->counts[0]) state |= ES_DISPLAY_REQUIRED;
        if (pr->counts[1]) state |= ES_SYSTEM_REQUIRED;
        if (pr->counts[2]) state |= ES_AWAYMODE_REQUIRED;
        if (pr->counts[3]) state |= ES_SYSTEM_REQUIRED;
    }
    return state;
}

static void notify_session_exec_state( unsigned int session_id, int one_shot )
{
    struct session_exec_seq *seq;
    unsigned int held;

    LIST_FOR_EACH_ENTRY( seq, &session_exec_seqs, struct session_exec_seq, entry )
    {
        if (!seq->event || !exec_state_counts_for( session_id, seq->session_id )) continue;
        held = compute_session_exec_state( seq->session_id );
        if (!one_shot && held == seq->last_held) continue;
        seq->last_held = held;
        set_event( seq->event );
    }
}

static void power_request_dump( struct object *obj, int verbose )
{
    struct power_request *pr = (struct power_request *)obj;
    fprintf( stderr, "PowerRequest session=%u counts=[%u,%u,%u,%u]\n",
             pr->session_id, pr->counts[0], pr->counts[1], pr->counts[2], pr->counts[3] );
}

static void power_request_destroy( struct object *obj )
{
    struct power_request *pr = (struct power_request *)obj;
    unsigned int session_id = pr->session_id;
    int had = pr->counts[0] || pr->counts[1] || pr->counts[2] || pr->counts[3];

    list_remove( &pr->entry );
    if (had) notify_session_exec_state( session_id, 0 );
}

static const struct object_ops power_request_ops =
{
    .size    = sizeof(struct power_request),
    .type    = &no_type,
    .dump    = power_request_dump,
    .destroy = power_request_destroy,
};

DECL_HANDLER(set_thread_execution_state)
{
    unsigned int new_state = req->state;

    /* 0 is valid: it changes nothing and tells the state */
    if ((new_state & ~ES_VALID_MASK) ||
        ((new_state & ES_AWAYMODE_REQUIRED) && !(new_state & ES_CONTINUOUS)))
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }
    reply->old_state = current->exec_state;
    if (new_state & ES_CONTINUOUS)
    {
        if (current->exec_state != new_state)
        {
            current->exec_state = new_state;
            notify_session_exec_state( current->process->session_id, 0 );
        }
    }
    else if (new_state)
    {
        unsigned int session_id = current->process->session_id;
        struct session_exec_seq *seq;

        if (!get_session_exec_seq( session_id, 1 )) return;
        LIST_FOR_EACH_ENTRY( seq, &session_exec_seqs, struct session_exec_seq, entry )
        {
            if (!exec_state_counts_for( session_id, seq->session_id )) continue;
            if (new_state & ES_DISPLAY_REQUIRED) seq->display_seq++;
            if (new_state & ES_SYSTEM_REQUIRED) seq->system_seq++;
        }
        notify_session_exec_state( session_id, 1 );
    }
}

DECL_HANDLER(get_session_execution_state)
{
    unsigned int session_id = current->process->session_id;
    struct session_exec_seq *seq;
    unsigned int state = compute_session_exec_state( session_id );

    seq = get_session_exec_seq( session_id, req->open_event != 0 );
    reply->state = state;
    reply->display_seq = seq ? seq->display_seq : 0;
    reply->system_seq = seq ? seq->system_seq : 0;
    reply->event = 0;
    if (req->open_event && seq)
    {
        if (!seq->event)
        {
            static const struct unicode_str empty;
            seq->event = create_event( NULL, empty, 0, 0, 0, NULL );
        }
        if (seq->event)
        {
            seq->last_held = state;
            reply->event = alloc_handle( current->process, seq->event, SYNCHRONIZE, 0 );
        }
    }
}

DECL_HANDLER(create_power_request)
{
    struct power_request *pr;

    if (!(pr = alloc_object( &power_request_ops ))) return;
    pr->session_id = current->process->session_id;
    memset( pr->counts, 0, sizeof(pr->counts) );
    list_add_tail( &power_request_list, &pr->entry );
    reply->handle = alloc_handle( current->process, pr, SYNCHRONIZE, 0 );
    release_object( pr );
}

DECL_HANDLER(set_power_request)
{
    struct power_request *pr;

    if (req->type >= WEX_POWER_REQUEST_COUNT)
    {
        set_error( STATUS_NOT_SUPPORTED );
        return;
    }
    if (!(pr = (struct power_request *)get_handle_obj( current->process, req->handle, 0, &power_request_ops )))
        return;
    if (req->set)
    {
        if (pr->counts[req->type] == ~0u) set_error( STATUS_INTEGER_OVERFLOW );
        else
        {
            pr->counts[req->type]++;
            if (pr->counts[req->type] == 1) notify_session_exec_state( pr->session_id, 0 );
        }
    }
    else
    {
        if (!pr->counts[req->type]) set_error( STATUS_NOT_SUPPORTED );
        else
        {
            pr->counts[req->type]--;
            if (!pr->counts[req->type]) notify_session_exec_state( pr->session_id, 0 );
        }
    }
    release_object( pr );
}
