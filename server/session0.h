/*
 * WineExplorer system tier (session 0)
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

#ifndef __WINE_SERVER_SESSION0_H
#define __WINE_SERVER_SESSION0_H

#include <sys/types.h>
#include "request.h"

/* create_process flag: a registry-only client of session 0, with the given token */
#define WEX_CREATE_REGISTRY_CLIENT 0x80000000
/* create_process flag (B241): a program admitted through a launch capability, with the given token */
#define WEX_CREATE_LAUNCH_CAP      0x40000000

/* session0_launchcap.c (B241): root's LocalSystem capability (one-use, or for a Unix program of root's and its
 * descendants); the client's end, or -1 with the error set */
extern int launch_cap_for_root( int one_use );

/* change notifications pending for one program: its relay in its own server, and session 0 for its client */
#define SESSION0_MAX_COOKIES 4096
/* the largest user hive session 0 holds (a larger one stays with the user's server) */
#define SESSION0_MAX_USER_HIVE (64 * 1024 * 1024)

extern int session0_server;   /* this server is session 0 */
extern int session0_client;   /* this server's programs get their machine registry from session 0 */
extern int session0_dev_mode( void );   /* development trust (WEX_SESSION0_DEV): link_policy maps nothing */

/* after sysrun_init and the options, before the registry is loaded */
extern void session0_init( int server_mode );
/* BXSRV-18 (1), session 0 only: the elevation switch is fixed (end of init_registry): it is recorded for root's
 * session step (session0.elevation), and the service manager is told that session 0 is ready */
extern void session0_switch_fixed( int enforced );
/* the account session 0 runs as (session0_user= in the configuration), whose saved machine hives a user's
 * server accepts; (uid_t)-1 when there is none */
extern uid_t session0_hive_owner(void);
/* a file of the user's hive this server serves, or its prefix directory, is in use as on Windows: 1 when ACCESS on
 * the file or directory that ST describes is refused */
struct stat;
extern int session0_hive_file_in_use( const struct stat *st, unsigned int access );
/* the requests a registry-only client may make */
extern int session0_request_allowed( enum request req );
/* R6: a block of process and thread ids for this server (wanted: one it held before; 0: a new one); 0 for none */
extern unsigned int session0_new_id_block( unsigned int wanted );
/* session 0: report a change to a registry-only client's relay */
extern void session0_relay_notify( struct process *process, unsigned int cookie );
/* a user's server: drop a process's relay, setting its pending events */
extern void session0_relay_release( struct process *process );

/* T4a, session 0 (registry.c): hold a user's hive for its server (agent), drop it; send it to the agent
 * (session0.c) */
struct sid;
extern unsigned int session0_load_user_hive( const struct sid *sid, int fd, void *agent );
extern void session0_unload_user_hive( void *agent, int save );
extern int session0_hive_replaceable( void *agent, void *asking );
/* B360: the file for the volatile keys, or NULL; the server process at an agent's end (0 when it has ended); does the
 * process with that start time still run */
extern const char *session0_volatile_path(void);
extern int session0_agent_process( void *agent, uid_t *uid, pid_t *pid, unsigned long long *start );
extern int session0_process_runs( pid_t pid, unsigned long long start );
extern int session0_send_hive( void *agent, int fd );
/* the agent wrote (ok) or failed to write the hive it was sent last; a failure makes it dirty again */
extern void session0_user_hive_saved( void *agent, int ok );
/* T4a, a user's server: session 0 has had its user hive (its own copy is never saved again); save that copy before the
 * first hand-over (registry.c; 0 when it could not be written); flush the hive at exit */
extern int session0_user_hive_given(void);
extern int session0_save_own_user_hive(void);
extern void session0_client_exit(void);

/* T5.2, a user's server (session0.c): a stream socket bridged to the named pipe of session 0 for the token, or
 * -1 with the error set */
struct token;
extern int session0_open_pipe( struct token *token, const WCHAR *name, data_size_t len, unsigned int access,
                               unsigned int sqos, unsigned int *granted, unsigned int *server_pid );
extern unsigned int session0_wait_pipe( struct token *token, const WCHAR *name, data_size_t len );
extern unsigned int pipe_bridge_query( const WCHAR *name, data_size_t len, uid_t uid, int session );
/* T5.2, session 0 (named_pipe.c): connect a session's opener to a pipe here over sock (owned from now on);
 * client_pid: the opener's process id, unique across servers (R6), or 0; lease: the serial of the lease of its block.
 * B284 (reverse): the same in a user's server, for session 0's opener */
extern unsigned int pipe_bridge_accept( struct token *token, const WCHAR *name, data_size_t len, int sock,
                                        uid_t uid, int session, int reverse, unsigned int client_pid,
                                        unsigned int lease, unsigned int access, unsigned int sqos,
                                        unsigned int *granted, unsigned int *server_pid,
                                        unsigned int *server_session );

/* B284 (docs/SESSION0_REVERSE_PIPES.md): session 0 reaches an ncalrpc endpoint of a linked session's server.
 * named_pipe.c: a user's server answers session 0's wait; either direction's client end over sock (owned) and the
 * check of its request */
struct object;
struct async;
struct process;
#define X_PIPE_DEFAULT_WAIT   6   /* seconds: a reverse placeholder's default wait (NMPWAIT_USE_DEFAULT_WAIT) */
extern unsigned int pipe_reverse_query( const WCHAR *name, data_size_t len, uid_t uid );
extern struct object *pipe_bridge_client( struct object *pipe, int sock, unsigned int access, unsigned int granted,
                                          unsigned int server_pid, unsigned int server_session,
                                          unsigned int options );
extern int pipe_bridge_request_ok( struct object *pipe, unsigned int access );
extern int is_lrpc_pipe_name( const WCHAR *name, data_size_t len );
/* session0_xpipe.c, session 0: R1 (may a name be looked up in the sessions? a name a session 0 process made), the
 * open and the wait of a placeholder; a user's server: the two X calls */
extern int x_pipe_reverse_allowed( const WCHAR *name, data_size_t len );
extern void x_pipe_remember( const WCHAR *name, data_size_t len, struct process *process );
extern struct object *x_pipe_open( struct object *pipe, const WCHAR *name, data_size_t len, unsigned int access,
                                   unsigned int options );
extern void x_pipe_wait( const WCHAR *name, data_size_t len, struct async *async, timeout_t timeout );
extern void x_pipe_process_ended( unsigned int pid );
struct x_peer;
struct wex_x_header;
extern void x_pipe_serve( struct x_peer *peer, const struct wex_x_header *hdr, const char *body, size_t size );
/* BXSRV-12 (wex_protect.c): a WEX_X_PROTECT from a linked server; the reply goes out at once */
extern void x_protect_serve( struct x_peer *peer, const struct wex_x_header *hdr, const char *body, size_t size );
/* registry.c (R1): the remembered set, a key of session 0's machine registry */
extern int lrpc_names_find( const WCHAR *name, data_size_t len, char *image, size_t size );
extern unsigned int lrpc_names_count(void);
extern int lrpc_names_at( unsigned int index, WCHAR *name, data_size_t *len, char *image, size_t size );
extern int lrpc_names_add( const WCHAR *name, data_size_t len, const char *image );
extern void lrpc_names_remove( const WCHAR *name, data_size_t len );
/* session0_xproc.c (R2, C2): the session the calling process launched into last (B216's launch record), or 0 */
extern unsigned int x_launch_session_of( unsigned int launcher_pid );
/* X0: a token from a description received on the link of the peer of account uid and session; NULL with *status set
 * (session0.c, docs/SESSION0_CROSS_SERVER.md, condition 1) */
extern struct token *link_bound_token( uid_t uid, unsigned int session, const void *desc, data_size_t size,
                                       unsigned int *status );
/* the same; with own_session, a user's server also takes a token of its own session (BWO-11: M3's process open and
 * its token call, for a session 0 program impersonating a client of this session) */
extern struct token *link_bound_token_own( uid_t uid, unsigned int session, const void *desc, data_size_t size,
                                           int own_session, unsigned int *status );
/* R6, session 0: the lease an opener's id came from is still its block's */
extern int session0_id_lease_current( unsigned int id, unsigned int serial );
/* X1, session 0: is a thread id in a block leased to the server with this pid, account and start time? */
extern int session0_id_leased_to( unsigned int id, pid_t pid, uid_t uid, unsigned long long start );
/* X3, session 0: the live server (not session 0) whose id block holds id: its pid and start time */
extern int session0_id_owner( unsigned int id, unsigned int *pid, unsigned long long *start );
/* X3 (session0_xproc.c): session 0 opens and queries a session's processes; their owner serves them */
struct x_rproc;
struct get_process_info_reply;
extern void x_process_init(void);
extern void x_section_init(void);
extern void x_process_ended( struct process *process );
extern int x_open_remote_process( process_id_t pid, unsigned int access, unsigned int attributes,
                                  obj_handle_t *handle );
extern struct x_rproc *x_remote_process_from_handle( obj_handle_t handle, unsigned int access, int *remote );
extern int x_is_remote_process_handle( obj_handle_t handle );
/* B216 step 2 (session0_xproc.c): a process a service starts in a linked session */
struct token;
struct startup_info_data;
extern int x_launch_start( struct token *token, unsigned int session, const struct startup_info_data *data,
                           unsigned int flags, file_pos_t file_id, file_pos_t file_size, file_pos_t file_dev,
                           obj_handle_t *handle );
extern int x_remote_thread_resume( obj_handle_t handle, unsigned int *prev );
extern int x_is_remote_handle( obj_handle_t handle );
extern int x_is_launch_process_handle( obj_handle_t handle );
extern data_size_t x_launch_child_env( unsigned int id, file_pos_t file_id, file_pos_t file_dev, file_pos_t file_size,
                                       char **out );
extern void x_launch_child_created( unsigned int id, struct process *process );
extern void x_remote_process_info( struct x_rproc *rproc, struct get_process_info_reply *reply );
extern const WCHAR *x_remote_process_image( struct x_rproc *rproc, data_size_t *len );
/* WineExplorer H1: wex_accounts.c */
extern struct object *accounts_call_start( unsigned int op, unsigned int verdict, unsigned int caller_uid,
                                           const void *body, data_size_t size );

#endif /* __WINE_SERVER_SESSION0_H */
