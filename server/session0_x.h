/*
 * WineExplorer system tier: the cross-server protocol on the session link (X0)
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

/* docs/SESSION0_CROSS_SERVER.md, M0 and "Appendix: X0 wire protocol". session0.c owns the session link's socket and
 * hands this file the X frames, the socket's writability and its end; this file keeps the epochs, the peers, the
 * owner's references, the holder's calls and references, the subscriptions and the caps. */

#ifndef __WINE_SERVER_SESSION0_X_H
#define __WINE_SERVER_SESSION0_X_H

#include <sys/types.h>
#include "wine/list.h"
#include "wine/wex_session0.h"

struct fd;
struct object;
struct token;
struct thread;
struct x_conn;
struct x_peer;

/* this server's epoch (pid, start time, nonce); before any link */
extern void x_init(void);

/* session0.c: a session link (its fd, no reference taken; the peer's account, Unix pid and session) now carries X
 * frames; this side's HELLO goes out at once */
extern struct x_conn *x_conn_create( struct fd *fd, uid_t uid, pid_t pid, unsigned int session );
/* one message of the link that starts with WEX_X_MAGIC (bad: cut, or more than one descriptor); fd: the one
 * descriptor that came with it, or -1. This file takes fd: it is closed unless the frame is the reply to a call of
 * this server that takes a descriptor (X5: a section OPEN, C4) */
extern void x_conn_frame( struct x_conn *conn, const void *buf, size_t size, int bad, int fd );
/* the socket can take more (POLLOUT) */
extern void x_conn_writable( struct x_conn *conn );
/* the link ended; conn is freed */
extern void x_conn_closed( struct x_conn *conn );
/* the poll events the connection wants (POLLIN unless held back, POLLOUT while frames are queued) */
extern int x_conn_events( const struct x_conn *conn );

/* An object kind that can be opened over the link (X1: global names, X3: processes; the lab: a counter) */
struct x_kind_ops
{
    unsigned int kind;  /* WEX_X_KIND_* */
    /* open name (bytes) for the caller's token (of account uid): the object (a reference for the caller), the rights
     * granted, and whether this open created it */
    unsigned int (*open)( const void *name, unsigned int size, unsigned int access, struct token *token, uid_t uid,
                          struct object **obj, unsigned int *granted, int *created );
    int (*ready)( struct object *obj );
    /* STATUS_SUCCESS (taken) or STATUS_TIMEOUT */
    unsigned int (*try_acquire)( struct object *obj );
    /* a success that could not be sent: give it back by the object's own rules */
    void (*give_back)( struct object *obj );
    /* X3, WEX_X_INFO (may be NULL: STATUS_NOT_SUPPORTED): the information about obj for a reference with the rights
     * granted; a malloc'ed reply body in *data */
    unsigned int (*info)( struct object *obj, unsigned int granted, unsigned int info_class, void **data,
                          size_t *size );
    /* X4, WEX_X_READ (may be NULL): size bytes of obj's memory at addr, for the rights granted; malloc'ed in *data */
    unsigned int (*read)( struct object *obj, unsigned int granted, unsigned long long addr, unsigned int size,
                          void **data, size_t *data_size );
    /* X4, WEX_X_TOKEN (may be NULL): obj's token described, after the check of access against its descriptor for the
     * caller's token; the rights given in *granted, the description malloc'ed in *data */
    unsigned int (*token)( struct object *obj, unsigned int granted, struct token *caller, unsigned int access,
                           unsigned int *token_granted, void **data, size_t *data_size );
    /* X5 (may be NULL): after a successful open (and for its replay after a relink), what the reply carries after
     * struct wex_x_granted (malloc'ed in *data) and the descriptor it sends (*fd, the caller's to close; -1: none) */
    unsigned int (*reply)( struct object *obj, unsigned int granted, int created, void **data, size_t *size,
                           int *fd );
    /* BWO-12, WEX_X_DUP (may be NULL: STATUS_NOT_SUPPORTED): a handle of obj (a process) for session 0: the reply
     * and the descriptor it sends (*fd, the caller's to close); BWO-13: caller and dest are session 0's caller and
     * process (dest NULL when they are the same token, both NULL with DUPLICATE_SAME_ACCESS) */
    unsigned int (*dup)( struct object *obj, unsigned int granted, const struct wex_x_dup_req *req,
                         struct token *caller, struct token *dest, struct wex_x_dup_reply *reply, int *fd,
                         struct object **dup );
};
extern void x_register_kind( const struct x_kind_ops *ops );
/* the object may have become ready: armed subscriptions on it get their notice */
extern void x_object_changed( struct object *obj );

/* The caller's identity for a request: the thread's effective token (its impersonation token, else its process's)
 * described; NULL with *status STATUS_BAD_IMPERSONATION_LEVEL for an identification or anonymous impersonation */
extern void *x_describe_caller( struct thread *thread, data_size_t *size, unsigned int *status );
extern void *x_describe_token( struct token *token, data_size_t *size, unsigned int *status );

/* ---- the holder's side ---- */

/* a reference this server holds into a peer: counted by its handles here; dead once the peer's epoch ended */
struct x_held
{
    struct list         entry;      /* in the list of all held references */
    struct x_peer      *peer;       /* NULL: the owner's epoch ended */
    unsigned long long  id;
    unsigned int        granted;
    unsigned int        handles;
    unsigned int        notices;    /* NOTICEs received */
    int                 hint;       /* a notice came and no try since */
    /* X3: called when a NOTICE comes for it, and once when it dies (peer set to NULL) */
    void              (*notify)( struct x_held *held, void *ctx );
    void               *ctx;
};

/* the completion of a call: status, and the reply's header and body (NULL when the call failed here) */
typedef void (*x_done_fn)( void *ctx, unsigned int status, const struct wex_x_header *reply, const void *body,
                           size_t body_size );

/* Send a request to peer and call done with its reply. STATUS_PENDING when sent (done comes later, exactly once);
 * otherwise the status, and done is not called. raw (the lab): no local caps. */
extern unsigned int x_call( struct x_peer *peer, unsigned int type, unsigned long long ref,
                            const void *body, size_t body_size, const void *desc, size_t desc_size,
                            const void *extra, size_t extra_size, int raw, x_done_fn done, void *ctx );
/* X5: x_call for a request whose reply may carry one descriptor (a section OPEN); done takes it with
 * x_reply_take_fd, or it is closed after done returns */
extern unsigned int x_call_fd( struct x_peer *peer, unsigned int type, unsigned long long ref,
                               const void *body, size_t body_size, const void *desc, size_t desc_size,
                               const void *extra, size_t extra_size, x_done_fn done, void *ctx );
/* X1: the call number of the last x_call that returned STATUS_PENDING */
extern unsigned int x_last_call(void);
/* in a done function of x_call_fd: the reply's descriptor (now the caller's), or -1 */
extern int x_reply_take_fd(void);
extern struct x_held *x_held_add( struct x_peer *peer, unsigned long long id, unsigned int granted );
extern struct x_held *x_held_find( unsigned long long id );
extern void x_held_free( struct x_held *held );
/* a user's server: its peer (session 0 at its current epoch); session 0: the peer of a session, or NULL */
extern struct x_peer *x_peer_of_session( unsigned int session );
/* session 0: the peer of the server process pid started at start (an id block's lessee), or NULL */
extern struct x_peer *x_peer_of_server( unsigned int pid, unsigned long long start );
/* the session of a peer's link (session 0 as owner: the peer's session; a user's server: 0) */
extern unsigned int x_peer_session( const struct x_peer *peer );
/* the account of a peer's server */
extern uid_t x_peer_uid( const struct x_peer *peer );
/* X5 helpers X1 shares: a creation's descriptor of only the token's default DACL; a holder object's descriptor
 * granting exactly the rights given (B183: make_proxy_sd) */
extern struct security_descriptor *x_default_creation_sd( struct token *token );
extern int x_proxy_set_sd( struct object *obj, unsigned int granted );

/* X1 (session0_xsync.c): the global kind's open for events, mutexes and semaphores (session 0); the result of a
 * session's call (x_object_result: the handle, or the error set) */
struct wex_x_global_open;
struct unicode_str;
struct security_descriptor;
extern unsigned int x_sync_open( const struct wex_x_global_open *go, const struct unicode_str *leaf,
                                 const struct security_descriptor *sd, unsigned int access, struct token *token,
                                 uid_t uid, struct object **obj, unsigned int *granted, int *created );
extern void x_sync_object_result( struct object *call, obj_handle_t *handle );
/* X1: an event, mutex or semaphore of session 0's (the global kind's reply), and that reply's body */
extern int x_is_global_sync( struct object *obj );
extern unsigned int x_sync_reply( struct object *obj, int created, void **data, size_t *size );
/* X1: a session's stand-in for one */
extern int is_x_rsync( struct object *obj );
/* BWO-12, session 0: a stand-in for an event of a session's server, over a reference to it (taken) */
extern struct object *x_rsync_from_dup( struct x_held *held );
/* X1, session 0: a wait's grant that never reached its holder goes back by the object's rules (an auto-reset event
 * is set again, a semaphore released; a mutex is abandoned with its owner's identity elsewhere) */
extern void x_sync_give_back( struct object *obj );
/* X1, session 0: a WEX_X_SYNC on a reference's object, for the rights in the owner's table */
extern unsigned int x_sync_serve( struct x_peer *peer, struct object *obj, unsigned int access,
                                  const struct wex_x_sync_req *req, struct wex_x_sync_reply *out );

/* X1: in a kind's open(), the peer it serves (else NULL) */
extern struct x_peer *x_opening_peer(void);
/* X1: does the thread id belong to the peer's server (a block session 0 leased to it, R6)? */
extern int x_peer_owns_id( const struct x_peer *peer, unsigned int id );

/* B216 step 2: a reply on peer's current link; a reference for peer to a process of this server */
extern void x_peer_reply( struct x_peer *peer, unsigned int type, unsigned int call, unsigned int status,
                          unsigned long long ref, const void *body, size_t size );
extern unsigned long long x_issue_process_ref( struct x_peer *peer, struct object *process, unsigned int access,
                                               struct token *token );
/* B284: a successful reply on peer's current link with one descriptor (taken; closed when the link is lost) */
extern void x_peer_reply_fd( struct x_peer *peer, const struct wex_x_header *req, const void *body, size_t size,
                             int fd );
/* B284: the peers session 0 has now (a linked session's server each), for a fan-out: up to max, their count */
extern unsigned int x_peers_list( struct x_peer **peers, unsigned int max );
/* B216 step 2 (session0_xlaunch.c, a user's server): a LAUNCH from session 0 (its reply comes later), a LAUNCH_CTL
 * (its status), and the end of session 0's epoch (its launches that never ran are ended) */
struct wex_x_header;
extern void x_launch_serve( struct x_peer *peer, const struct wex_x_header *hdr, const char *body, size_t size );
extern unsigned int x_launch_ctl_serve( struct x_peer *peer, const char *body, size_t size );
extern void x_launch_peer_gone( struct x_peer *peer );

/* ---- for the lab (wex_x0lab.c) ---- */

/* one line per peer, as the owner sees it, into buf; the length */
extern size_t x_peers_report( char *buf, size_t size );
extern void x_own_epoch( struct wex_x_epoch *epoch );
/* the owner holds PING answers (as requests in flight) while on; off sends them */
extern void x_set_defer( int on );
/* a holder stops (or starts again) reading its link to peer */
extern void x_peer_pause( struct x_peer *peer, int paused );
extern unsigned int x_peer_calls( struct x_peer *peer );
/* the next HELLO this server sends names another pid (the lab's test of the peer's check) */
extern int x_lab_forge_hello;
/* how long a peer whose link is lost is kept (WEX_X_LOST_SECONDS; the lab shortens it) */
extern unsigned int x_lost_seconds;
/* a frame of only a header, as given (the lab: replies, notices and HELLOs that must not be answered) */
extern int x_send_raw_header( struct x_peer *peer, unsigned int type, unsigned int call, unsigned long long ref,
                              int with_fd );
extern struct list x_all_held;
/* the token session 0 built for the newest reference it issued (a reference), or NULL */
extern struct token *x_lab_last_ref_token(void);

#endif /* __WINE_SERVER_SESSION0_X_H */
