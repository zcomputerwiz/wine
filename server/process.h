/*
 * Wine server processes
 *
 * Copyright (C) 1999 Alexandre Julliard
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

#ifndef __WINE_SERVER_PROCESS_H
#define __WINE_SERVER_PROCESS_H

#include "object.h"
#include "wine/rbtree.h"

struct atom_table;
struct handle_table;
struct startup_info;
struct job;

/* process startup state */
enum startup_state { STARTUP_IN_PROGRESS, STARTUP_DONE, STARTUP_ABORTED };

/* process structures */

struct process
{
    struct object        obj;             /* object header */
    struct object       *sync;            /* sync object for wait/signal */
    struct list          entry;           /* entry in system-wide process list */
    struct list          e1s_profile_entry; /* includes pending children before their first thread */
    int                  e1s_profile_dead;  /* final native death, not a retained process handle */
    int                  e1s_profile_unstarted; /* initial CREATE_SUSPENDED thread never resumed */
    int                  e1s_profile_thread_seen;
    struct token        *e1s_profile_issued; /* exact explicit creation token, not the internal duplicate */
    unsigned char        e1s_profile_lease_id[16]; /* nonzero after S14b commit */
    unsigned int         e1s_profile_sid[5]; /* committed SID survives primary replacement */
    process_id_t         parent_id;       /* parent process id (at the time of creation) */
    struct list          thread_list;     /* thread list */
    struct debug_obj    *debug_obj;       /* debug object debugging this process */
    struct debug_event  *debug_event;     /* debug event being sent to debugger */
    struct handle_table *handles;         /* handle entries */
    struct fd           *msg_fd;          /* fd for sendmsg/recvmsg */
    process_id_t         id;              /* id of the process */
    process_id_t         group_id;        /* group id of the process */
    unsigned int         session_id;      /* session id */
    struct timeout_user *sigkill_timeout; /* timeout for final SIGKILL */
    timeout_t            sigkill_delay;   /* delay before final SIGKILL */
    unsigned short       machine;         /* client machine type */
    unsigned int         page_size;       /* client page size */
    int                  unix_pid;        /* Unix pid for final SIGKILL */
    int                  exit_code;       /* process exit code */
    int                  running_threads; /* number of threads running in this process */
    int                  user_threads;    /* number of user threads running in this process */
    timeout_t            start_time;      /* absolute time at process start */
    timeout_t            end_time;        /* absolute time at process end */
    affinity_t           affinity;        /* process affinity mask */
    int                  priority;        /* priority class */
    int                  base_priority;   /* base priority to calculate thread priority */
    int                  disable_boost;   /* disable priority boost */
    int                  suspend;         /* global process suspend count */
    unsigned int         is_system:1;     /* is it a system process? */
    unsigned int         debug_children:1;/* also debug all child processes */
    unsigned int         is_terminating:1;/* is process terminating? */
    data_size_t          imagelen;        /* length of image path in bytes */
    WCHAR               *image;           /* main exe image full path */
    data_size_t          cmdlinelen;      /* length of the command line in bytes */
    WCHAR               *cmdline;         /* command line given at creation (ProcessCommandLineInformation) */
    struct job          *job;             /* job object associated with this process */
    struct list          job_entry;       /* list entry for job object */
    struct list          asyncs;          /* list of async object owned by the process */
    struct list          locks;           /* list of file locks owned by the process */
    struct list          classes;         /* window classes owned by the process */
    struct console      *console;         /* console input */
    enum startup_state   startup_state;   /* startup state */
    struct startup_info *startup_info;    /* startup info while init is in progress */
    struct event        *idle_event;      /* event for input idle */
    obj_handle_t         winstation;      /* main handle to process window station */
    obj_handle_t         desktop;         /* handle to desktop to use for new threads */
    struct token        *token;           /* security token associated with this process */
    struct list          views;           /* list of memory views */
    struct rb_tree       views_tree;      /* rbtree of memory views */
    client_ptr_t         peb;             /* PEB address in client address space */
    struct dir_cache    *dir_cache;       /* map of client-side directory cache */
    unsigned int         trace_data;      /* opaque data used by the process tracing mechanism */
    struct rawinput_device *rawinput_devices;     /* list of registered rawinput devices */
    unsigned int         rawinput_device_count;   /* number of registered rawinput devices */
    const struct rawinput_device *rawinput_mouse; /* rawinput mouse device, if any */
    const struct rawinput_device *rawinput_kbd;   /* rawinput keyboard device, if any */
    struct list          rawinput_entry;  /* entry in the rawinput process list */
    struct list          kernel_object;   /* list of kernel object pointers */
    struct pe_image_info image_info;      /* main exe image info */
    int                  peer_pid;        /* SO_PEERCRED pid of the connection (not the client-sent unix_pid) */
    unsigned int         peer_uid;        /* SO_PEERCRED effective uid, or for a child its maker's record; -1 if unknown */
    unsigned int         peer_gid;        /* SO_PEERCRED effective gid, or for a child its maker's record; -1 if unknown */
    unsigned int         sysrun_protected:1; /* system role descriptor on the process and its threads (sysrun.c) */
    unsigned int         sysrun_account:2;   /* SERVICE_ACCOUNT_* of the descriptor */
    unsigned int         sysrun_pending:1;   /* system group root process: SYSTEM token once its main image is verified */
    unsigned int         wex_broker_image:1;  /* first executable image is machine-root wexelevate.exe (sysrun.c) */
    unsigned int         wex_image_seen:1;    /* broker recognition decided once, on the first executable image */
    unsigned int         wex_dialog_image:1;  /* R8: protected dialog whose first executable image is consent.exe */
    unsigned int         usd_version_right:1; /* B244: may set the user shared data's version fields, one call */
    struct luid          wex_broker_token_id; /* primary token at recognition; another primary is not the broker */
    struct process      *wex_creator;        /* E1-S18e R8: the verified broker that created this dialog (retained) */
    struct object       *wex_protected[4];   /* the dialog's two pipes, both ends, protected with it */
    struct list          wex_dialog_entry;   /* entry in the protected dialog list */
    int                  wex_pin_pidfd;      /* kernel pin from the dialog loader's first fd transfer, or the launch
                                                capability's admission (B241), else -1 */
    int                  wex_pin_pid;        /* SCM_CREDENTIALS pid and uid of that transfer */
    unsigned int         wex_pin_uid;
    unsigned int         wex_registry_client:1; /* system tier: a registry-only client of session 0 */
    struct object       *wex_relay;            /* system tier: where session 0 reports changes of its keys */
    unsigned int         wex_relay_cookies;    /* system tier: notification cookies held for a registry client */
    unsigned int         e1s6_broker_image:1; /* lab only: mapped machine-root wexelevate image */
    unsigned int         e1s6_image_seen:1;
    struct process      *initial_creator;      /* B245: the process that created it, until its initial thread exists */
    struct token        *startup_token;        /* B369: the token its creator made it with, while it starts */
    struct process      *startup_creator;      /* B369: its creator, as long as startup_token is kept */
    unsigned char        protection;           /* B238: PS_PROTECTION byte, 0 for an unprotected process (protection.c) */
    struct process      *pp_creator;           /* B238: the process that created a protected process (retained) */
    unsigned long long   e1s6_broker_generation; /* fresh for each registration; server-issued */
    struct token        *e1s6_primary;
    struct luid          e1s6_token_id, e1s6_modified_id;
    unsigned int         user_handles;      /* current USER handle count (user.c) */
    unsigned int         user_handles_peak; /* peak USER handle count */
    data_size_t          icon_copies;       /* size of the pictures of its icons (user.c) */
    client_ptr_t         gdi_handles_addr;  /* address of win32u's { current, peak } GDI handle counts */
#ifdef WEX_E1S6_TRANSPORT_TEST
    int                  e1s6_control_fd;     /* lab only: retained S6 control socket duplicate */
#endif
};

/* process functions */

extern unsigned int alloc_ptid( void *ptr );
extern int ptid_add_block( unsigned int block );
extern unsigned int ptid_block( unsigned int i );
extern void free_ptid( unsigned int id );
extern int process_e1s_profile_busy( const struct sid * );
extern int wex_handle_allowed( struct process *dst, struct object *obj );
extern int any_process( int (*cb)(struct process *, void *), void *user );
extern unsigned int process_e1s_profile_committable( struct process * );
extern int pidfd_pid( int pidfd );
extern void process_join_job( struct process *process, struct object *job );  /* B241 */
extern int process_job_ended( struct object *job );  /* B241 R2 */
#ifdef WEX_E1S6_TRANSPORT_TEST
extern int wex_dialog_pass_credentials( int fd );
extern int process_pin_matches( struct process *process );
extern int process_unstarted_suspended( struct process *process );
#endif
extern void *get_ptid_entry( unsigned int id );
extern struct token *session_logon_token(void);
extern void end_launch_process( struct process *process );
extern struct process *create_process( int fd, struct process *parent, unsigned int flags,
                                       const struct startup_info_data *info,
                                       const struct security_descriptor *sd, const obj_handle_t *handles,
                                       unsigned int handle_count, struct token *token );
extern data_size_t get_process_startup_info_size( struct process *process );
extern struct thread *get_process_first_thread( struct process *process );
extern struct process *get_process_from_id( process_id_t id );
extern struct process *get_process_from_handle( obj_handle_t handle, unsigned int access );
extern struct debug_obj *get_debug_obj( struct process *process, obj_handle_t handle, unsigned int access );
extern unsigned char debug_obj_protection( struct debug_obj *debug_obj );
extern int process_set_debugger( struct process *process, struct thread *thread );
extern void debugger_detach( struct process *process, struct debug_obj *debug_obj );
extern int set_process_debug_flag( struct process *process, int flag );

extern void add_process_thread( struct process *process,
                                struct thread *thread );
extern void remove_process_thread( struct process *process,
                                   struct thread *thread );
extern void suspend_process( struct process *process );
extern void resume_process( struct process *process );
extern void kill_process( struct process *process, int violent_death );
extern int is_process_token( struct token *token );
extern void processes_lose_system_group( struct token *token );
extern void process_startup_handle_given( struct object *obj, struct process *holder, unsigned int access );  /* B369 */
extern void kill_console_processes( struct thread *renderer, int exit_code );
extern void detach_debugged_processes( struct debug_obj *debug_obj, int exit_code );
extern void enum_processes( int (*cb)(struct process*, void*), void *user);
extern void set_process_base_priority( struct process *process, int base_priority );

/* console functions */
extern struct thread *console_get_renderer( struct console *console );

/* process tracing mechanism to use */
#ifdef __APPLE__
#define USE_MACH
#elif defined(__sun)
#define USE_PROCFS
#else
#define USE_PTRACE
#endif

extern void init_tracing_mechanism(void);
extern void init_process_tracing( struct process *process );
extern void finish_process_tracing( struct process *process );
extern int read_process_memory( struct process *process, client_ptr_t ptr, data_size_t size, char *dest );
extern int read_process_memory_vm_only( struct process *process, client_ptr_t ptr, data_size_t size, char *dest );
extern int write_process_memory( struct process *process, client_ptr_t ptr, data_size_t size, const char *src,
                                 data_size_t *written );

static inline process_id_t get_process_id( struct process *process ) { return process->id; }

static inline int is_process_init_done( struct process *process )
{
    return process->startup_state == STARTUP_DONE;
}

static inline int is_wow64_process( struct process *process )
{
    return is_machine_64bit( native_machine ) && !is_machine_64bit( process->machine );
}

extern unsigned int process_map_access( struct object *obj, unsigned int access );
extern unsigned int default_session_id;  /* the session of this server's logon; from session 0 when it is used */
extern struct process *usd_sender;       /* B244: the process that may set the user shared data (process.c) */
extern int usd_set;                      /* B244: the user shared data's static fields have been set */
extern int usd_version_set;              /* B244: its version fields have been set (once per server) */
extern void usd_offer_sender( struct process *process );

/* protected processes (B238, protection.c) */
extern int protection_dominates( unsigned char a, unsigned char b );
extern int object_is_protected( struct object *obj );
extern int protection_permits( struct object *obj, unsigned int access, struct process *holder );
extern unsigned int protection_creator_access( struct object *obj, unsigned int access, struct process *creator );
extern unsigned int protection_token_mask( struct process *owner, struct process *holder );
extern int protection_duplicate_access( struct object *obj, unsigned int *access, struct process *dst,
                                        int same_access );
extern unsigned int protection_for_new_process( struct process *creator, unsigned int flags, unsigned int requested,
                                                unsigned char *prot );

#endif  /* __WINE_SERVER_PROCESS_H */
