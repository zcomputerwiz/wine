/*
 * Wine server threads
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

#ifndef __WINE_SERVER_THREAD_H
#define __WINE_SERVER_THREAD_H

#include "object.h"

/* thread structure */

struct process;
struct thread_wait;
struct thread_apc;
struct debug_obj;
struct debug_event;
struct msg_queue;
struct completion_wait;

enum run_state
{
    RUNNING,    /* running normally */
    TERMINATED  /* terminated */
};

/* descriptor for fds currently in flight from client to server */
struct inflight_fd
{
    int client;  /* fd on the client side (or -1 if entry is free) */
    int server;  /* fd on the server side */
};
#define MAX_INFLIGHT_FDS 16  /* max number of fds in flight per thread */

struct thread
{
    struct object          obj;           /* object header */
    struct object         *sync;          /* sync object for wait/signal */
    struct inproc_sync    *alert_sync;    /* inproc sync for user apc alerts */
    struct list            entry;         /* entry in system-wide thread list */
    struct list            proc_entry;    /* entry in per-process thread list */
    struct list            desktop_entry; /* entry in per-desktop thread list */
    struct process        *process;
    thread_id_t            id;            /* thread id */
    struct list            mutex_list;    /* list of currently owned mutexes */
    struct list            d3dkmt_mutexes;/* list of currently owned d3dkmt mutexes */
    unsigned int           system_regs;   /* which system regs have been set */
    struct msg_queue      *queue;         /* message queue */
    struct thread_wait    *wait;          /* current wait condition if sleeping */
    struct list            system_apc;    /* queue of system async procedure calls */
    struct list            user_apc;      /* queue of user async procedure calls */
    struct inflight_fd     inflight[MAX_INFLIGHT_FDS];  /* fds currently in flight */
    unsigned int           error;         /* current error code */
    union generic_request  req;           /* current request */
    void                  *req_data;      /* variable-size data for request */
    unsigned int           req_toread;    /* amount of data still to read in request */
    void                  *reply_data;    /* variable-size data for reply */
    unsigned int           reply_size;    /* size of reply data */
    unsigned int           reply_towrite; /* amount of data still to write in reply */
    struct fd             *request_fd;    /* fd for receiving client requests */
    struct fd             *reply_fd;      /* fd to send a reply to a client */
    struct fd             *wait_fd;       /* fd to use to wake a sleeping client */
    enum run_state         state;         /* running state */
    int                    exit_code;     /* thread exit code */
    int                    unix_pid;      /* Unix pid of client */
    int                    unix_tid;      /* Unix tid of client */
    struct context        *context;       /* current context */
    client_ptr_t           suspend_cookie;/* wait cookie of suspending select */
    client_ptr_t           teb;           /* TEB address (in client address space) */
    client_ptr_t           entry_point;   /* entry point (in client address space) */
    affinity_t             affinity;      /* affinity mask */
    int                    priority;      /* current thread priority */
    int                    base_priority; /* base priority level (relative to process base priority class) */
    int                    page_priority; /* page priority level */
    int                    disable_boost; /* disable thread priority boost */
    int                    suspend;       /* suspend count */
    bool                   is_system;     /* system thread (kernel mode only) */
    bool                   dbg_hidden;    /* hidden from debugger */
    bool                   bypass_proc_suspend; /* will still run if the process is suspended */
    obj_handle_t           desktop;       /* desktop handle */
    int                    desktop_users; /* number of objects using the thread desktop */
    timeout_t              creation_time; /* Thread creation time */
    timeout_t              exit_time;     /* Thread exit time */
    struct token          *token;         /* security token associated with this thread */
    struct list            kernel_object; /* list of kernel object pointers */
    data_size_t            desc_len;      /* thread description length in bytes */
    WCHAR                 *desc;          /* thread description string */
    struct completion_wait *completion_wait; /* completion port wait object the thread is associated with */
    unsigned int           io_priority;   /* I/O priority hint */
    unsigned int           exec_state;    /* SetThreadExecutionState continuous flags */
};

extern struct thread *current;

/* thread functions */

extern struct thread *create_thread( int fd, struct process *process,
                                     const struct security_descriptor *sd );
extern struct thread *get_thread_from_id( thread_id_t id );
extern int thread_of_process( struct object *obj, struct process *process );
extern struct thread *get_thread_from_handle( obj_handle_t handle, unsigned int access );
extern struct thread *get_thread_from_tid( int tid );
extern struct thread *get_thread_from_pid( int pid );
extern struct thread *get_wait_queue_thread( struct wait_queue_entry *entry );

/* WineExplorer X1: waits and mutex owners in another server; peer is the X layer's link, tid that server's thread.
 * peer is compared as a pointer: the X layer calls abandon_remote_mutexes( peer, 0 ) before it frees a peer, so a
 * new peer at the same address never inherits a dead one's mutexes. */
struct remote_owner
{
    const void  *peer;
    thread_id_t  tid;
};
/* remote_wait_start() accepts events, mutexes and semaphores only (others give STATUS_OBJECT_TYPE_MISMATCH: their
 * callbacks expect a waiter thread). done() runs inside wake_up()'s walk of an object's wait queue, after the wait
 * has dropped its own object references: it must only record the status and queue the reply. It must not release
 * object references (the X layer defers that, or an object could be destroyed under wake_up()), wait, signal, wake,
 * or call remote_wait_cancel() (asserted). */
typedef void (*remote_wait_done_fn)( void *ctx, unsigned int status );
extern const struct remote_owner *get_wait_queue_remote_owner( struct wait_queue_entry *entry );
extern unsigned int remote_wait_start( struct object *objects[], unsigned int count, int wait_all,
                                       const struct remote_owner *owner, remote_wait_done_fn done, void *ctx,
                                       struct thread_wait **ret );
extern void remote_wait_cancel( struct thread_wait *wait );
extern unsigned int remote_mutex_grab( struct object *obj, const struct remote_owner *owner );
extern unsigned int remote_mutex_release( struct object *obj, const struct remote_owner *owner, unsigned int *prev );
extern unsigned int remote_mutex_give_back( struct object *obj, const struct remote_owner *owner, int abandoned );
extern unsigned int remote_mutex_query( struct object *obj, const struct remote_owner *owner,
                                        unsigned int *count, int *owned, int *abandoned );
extern void abandon_remote_mutexes( const void *peer, thread_id_t tid );
/* WineExplorer X1, a session's server (session0_xsync.c): a wait on stand-ins becomes a wait on one remote wait call
 * (NULL when none is involved; NULL with *error when it cannot be served); before a timeout or user APC ends such a
 * wait, 1 to let it end, 0 while its cancel is answered; a thread's end withdraws its remote waits */
extern struct object *x_wait_route( struct object **objects, unsigned int count, const obj_handle_t *handles,
                                    int wait_all, int flags, unsigned int *error );
extern int x_wait_decided( struct object *obj, unsigned int status );
extern void x_thread_end( struct thread *thread );

extern enum select_opcode get_wait_queue_select_op( struct wait_queue_entry *entry );
extern client_ptr_t get_wait_queue_key( struct wait_queue_entry *entry );
extern void make_wait_abandoned( struct wait_queue_entry *entry );
extern void set_wait_status( struct wait_queue_entry *entry, int status );
extern void stop_thread( struct thread *thread );
extern int wake_thread( struct thread *thread );
extern int wake_thread_queue_entry( struct wait_queue_entry *entry );
extern int add_queue( struct object *obj, struct wait_queue_entry *entry );
extern void remove_queue( struct object *obj, struct wait_queue_entry *entry );
extern void kill_thread( struct thread *thread, int violent_death );
extern int is_obj_signaled( struct object *obj );
extern void wake_up_completion_packets( struct object *obj );
extern void wake_up( struct object *obj, int max );
extern int thread_queue_apc( struct process *process, struct thread *thread, struct object *owner, const union apc_call *call_data );
extern void thread_cancel_apc( struct thread *thread, struct object *owner, enum apc_type type );
extern int thread_add_inflight_fd( struct thread *thread, int client, int server );
extern int thread_get_inflight_fd( struct thread *thread, int client );
extern struct token *thread_get_impersonation_token( struct thread *thread );
extern int get_effective_thread_priority( struct thread *thread );
extern unsigned int set_thread_priority( struct thread *thread, int priority );
extern unsigned int set_thread_base_priority( struct thread *thread, int base_priority );
extern void set_thread_disable_boost( struct thread *thread, int disable_boost );
extern int set_thread_affinity( struct thread *thread, affinity_t affinity );
extern int suspend_thread( struct thread *thread );
extern int resume_thread( struct thread *thread );

/* ptrace functions */

extern void sigchld_callback(void);
extern void init_thread_context( struct thread *thread );
extern void get_thread_context( struct thread *thread, struct context_data *context, unsigned int flags );
extern void set_thread_context( struct thread *thread, const struct context_data *context, unsigned int flags );
extern int send_thread_signal( struct thread *thread, int sig );

extern unsigned int global_error;  /* global error code for when no thread is current */

static inline unsigned int get_error(void)       { return current ? current->error : global_error; }
static inline void set_error( unsigned int err ) { global_error = err; if (current) current->error = err; }
static inline void clear_error(void)             { set_error(0); }
static inline void set_win32_error( unsigned int err ) { set_error( 0xc0010000 | err ); }

static inline thread_id_t get_thread_id( struct thread *thread ) { return thread->id; }

#endif  /* __WINE_SERVER_THREAD_H */
