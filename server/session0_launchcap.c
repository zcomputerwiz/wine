/*
 * WineExplorer system tier: launch capabilities, how a Unix program reaches session 0's server (B241)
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

/* docs/SESSION0_LAUNCH_CAPABILITY.md. Session 0's server no longer serves programs that connect to its master
 * socket (a parentless connection used to become LocalSystem: any service's Unix script running "wine x" ran x as
 * SYSTEM). A program reaches it through a capability instead: one end of a socket pair the server issued and serves,
 * named in the environment as WINE_S0_LAUNCH_FD. Each connection through it is a separate admission: the connecting
 * program sends one end of a fresh socket pair (SCM_RIGHTS); the kernel attaches its credentials and a pidfd
 * (SO_PASSCRED, SO_PASSPIDFD on this end, never SO_PEERCRED, which names a socket pair's creator); the server makes
 * a new process of it with its own copy of the capability's token, in the capability's job.
 *
 * Two kinds:
 * - a process of session 0 asks for one when ntdll starts a Unix program (get_launch_capability): bound at issue time
 *   to a copy of the issuer's primary token, its job and its session; any number of admissions, as long as some
 *   process holds the descriptor (the script's own children inherit it); never for a protected process's children;
 * - root asks for one on session 0's link socket (WEX_SESSION0_ROOT_LAUNCH, wex-s0-run): LocalSystem, as session
 *   0's own programs started from root were before; one-use (it ends with its admission), or for a Unix program
 *   root starts (wex-s0-run --unix: winetricks, wex-domain-state.sh) as long as that program's tree holds it.
 * Closing the descriptor loses it: a program that closed it or dropped the variable is refused (fail closed). */

#include "config.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/socket.h>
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
#include "sysrun.h"
#include "session0.h"

struct launch_cap
{
    struct object   obj;
    struct fd      *fd;         /* the server's end */
    struct token   *token;      /* the copy taken at issue time; each admission gets its own copy of it */
    struct object  *job;        /* the issuer's job, or NULL */
    process_id_t    issuer;     /* the issuing process (the admitted programs' parent id); 0 for root's */
    int             one_use;    /* root's: ends with its admission */
    unsigned int    admitted;
};

static void launch_cap_dump( struct object *obj, int verbose );
static void launch_cap_destroy( struct object *obj );
static void launch_cap_poll_event( struct fd *fd, int event );

static const struct object_ops launch_cap_ops =
{
    .size    = sizeof(struct launch_cap),
    .type    = &no_type,
    .dump    = launch_cap_dump,
    .destroy = launch_cap_destroy,
};

static const struct fd_ops launch_cap_fd_ops = { .poll_event = launch_cap_poll_event };

static void launch_cap_dump( struct object *obj, int verbose )
{
    struct launch_cap *cap = (struct launch_cap *)obj;
    fprintf( stderr, "Launch capability issuer=%04x one_use=%d admitted=%u\n", cap->issuer, cap->one_use, cap->admitted );
}

static void launch_cap_destroy( struct object *obj )
{
    struct launch_cap *cap = (struct launch_cap *)obj;

    if (cap->fd) release_object( cap->fd );
    if (cap->token) release_object( cap->token );
    if (cap->job) release_object( cap->job );
}

/* the end of the capability: no admission any more; the object goes with its last reference */
static void launch_cap_end( struct launch_cap *cap )
{
    if (!cap->fd) return;
    set_fd_events( cap->fd, -1 );
    release_object( cap->fd );
    cap->fd = NULL;
    release_object( cap );  /* the reference its fd's events held */
}

/* one admission message: exactly one descriptor (the program's end of its new connection), the credentials and a
 * pidfd the kernel attached, the pidfd naming the live process the credentials name, of this server's own uid.
 * Returns the descriptor and the pidfd (*pin, the caller's), or -1 with every received descriptor closed. */
static int admission_message( struct msghdr *msg, struct ucred *cred, int *pin )
{
    struct cmsghdr *cmsg;
    int rights = 0, creds = 0, pidfds = 0, pidfd = -1, fd = -1, ok = 1, v;
    size_t i, n;

    memset( cred, 0, sizeof(*cred) );
    *pin = -1;
    if (msg->msg_flags & (MSG_CTRUNC | MSG_TRUNC)) ok = 0;
    for (cmsg = CMSG_FIRSTHDR( msg ); cmsg; cmsg = CMSG_NXTHDR( msg, cmsg ))
    {
        if (cmsg->cmsg_level == SOL_SOCKET && cmsg->cmsg_type == SCM_RIGHTS)
        {
            n = cmsg->cmsg_len >= CMSG_LEN(0) ? (cmsg->cmsg_len - CMSG_LEN(0)) / sizeof(int) : 0;
            for (i = 0; i < n; i++)
            {
                memcpy( &v, CMSG_DATA(cmsg) + i * sizeof(int), sizeof(int) );
                if (!rights && n == 1) fd = v;
                else close( v );
            }
            if (rights++ || n != 1) ok = 0;
        }
        else if (cmsg->cmsg_level == SOL_SOCKET && cmsg->cmsg_type == SCM_PIDFD &&
                 cmsg->cmsg_len == CMSG_LEN(sizeof(int)))
        {
            memcpy( &v, CMSG_DATA(cmsg), sizeof(int) );
            if (!pidfds) pidfd = v;
            else close( v );
            if (pidfds++) ok = 0;
        }
        else if (cmsg->cmsg_level == SOL_SOCKET && cmsg->cmsg_type == SCM_CREDENTIALS &&
                 cmsg->cmsg_len == CMSG_LEN(sizeof(*cred)))
        {
            if (!creds) memcpy( cred, CMSG_DATA(cmsg), sizeof(*cred) );
            if (creds++) ok = 0;
        }
        else ok = 0;
    }
    if (!rights || !creds || !pidfds || fd == -1 || pidfd == -1) ok = 0;
    if (ok && (pidfd_pid( pidfd ) != cred->pid || cred->uid != getuid())) ok = 0;
    if (ok)
    {
        fcntl( pidfd, F_SETFD, FD_CLOEXEC );
        *pin = pidfd;  /* kept: B238's admission records */
        pidfd = -1;
    }
    if (pidfd != -1) close( pidfd );
    if (!ok && fd != -1)
    {
        close( fd );
        fd = -1;
    }
    return fd;
}

static void launch_cap_poll_event( struct fd *fd, int event )
{
    struct launch_cap *cap = get_fd_user( fd );
    char data, control[CMSG_SPACE(sizeof(int)) + CMSG_SPACE(sizeof(struct ucred)) + CMSG_SPACE(sizeof(int)) + 64];
    struct iovec vec = { &data, 1 };
    struct msghdr msg;
    struct process *process;
    struct token *token;
    struct ucred cred;
    ssize_t ret;
    int client, pin;

    if (!(event & POLLIN))
    {
        launch_cap_end( cap );  /* every holder closed its end */
        return;
    }
    memset( &msg, 0, sizeof(msg) );
    msg.msg_iov = &vec;
    msg.msg_iovlen = 1;
    msg.msg_control = control;
    msg.msg_controllen = sizeof(control);
    ret = recvmsg( get_unix_fd( fd ), &msg, MSG_DONTWAIT | MSG_CMSG_CLOEXEC );
    if (ret == -1 && (errno == EAGAIN || errno == EINTR)) return;
    if (ret <= 0)
    {
        launch_cap_end( cap );
        return;
    }
    if ((client = admission_message( &msg, &cred, &pin )) == -1)
    {
        fprintf( stderr, "session0: a connection through a launch capability of process %04x refused: no valid "
                 "credentials, pidfd and descriptor (pid %d uid %u)\n", cap->issuer, (int)cred.pid,
                 (unsigned int)cred.uid );
        return;
    }
    if (cap->job && process_job_ended( cap->job ))
    {
        /* R2: the issuer's job was terminated; a script still running admits nothing more into it */
        fprintf( stderr, "session0: a connection through a launch capability of process %04x refused: its job was "
                 "terminated (pid %d uid %u)\n", cap->issuer, (int)cred.pid, (unsigned int)cred.uid );
        close( client );
        close( pin );
        launch_cap_end( cap );
        return;
    }
    fcntl( client, F_SETFL, O_NONBLOCK );
    /* a separate admission: its own process object and its own copy of the token taken at issue time */
    if (!(token = token_duplicate( cap->token, TRUE, SecurityAnonymous, NULL, NULL, 0, NULL, 0, 0 )))
    {
        close( client );
        close( pin );
        return;
    }
    process = create_process( client, NULL, WEX_CREATE_LAUNCH_CAP, NULL, NULL, NULL, 0, token );
    release_object( token );
    if (process)
    {
        struct thread *thread;

        process->peer_pid = cred.pid;  /* the kernel's credentials, never the connection's creator */
        process->peer_uid = cred.uid;
        process->peer_gid = cred.gid;
        process->wex_pin_pidfd = pin;  /* the admission's pidfd, the process's from here on (closed with it) */
        process->wex_pin_pid = cred.pid;
        process->wex_pin_uid = cred.uid;
        pin = -1;
        process->parent_id = cap->issuer;
        /* B244: root's capability (LocalSystem through wex-s0-run) may give session 0 the user shared data's sender;
         * a process's capability never does: its token is the issuer's, possibly a lesser one */
        if (!cap->issuer) usd_offer_sender( process );
        if (cap->job) process_join_job( process, cap->job );
        if ((thread = create_thread( -1, process, NULL ))) add_process_thread( process, thread );
        cap->admitted++;
        fprintf( stderr, "session0: Unix program pid %d admitted as process %04x through the %s launch capability%s\n",
                 (int)cred.pid, process->id, cap->one_use ? "root's" : "process's",
                 cap->issuer ? "" : " (LocalSystem)" );
        release_object( process );
    }
    if (pin != -1) close( pin );
    if (cap->one_use) launch_cap_end( cap );
}

/* a new capability with this token (taken), job and issuer; the client's end, or -1 with the error set */
static int launch_cap_create( struct token *token, struct object *job, process_id_t issuer, int one_use )
{
    struct launch_cap *cap;
    int sv[2], on = 1, value = 0;
    socklen_t len = sizeof(value);

    if (socketpair( AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv ) == -1)
    {
        file_set_error();
        release_object( token );
        return -1;
    }
    /* the kernel's credentials and pidfd on every admission message (fail closed where the kernel has no pidfds) */
    if (setsockopt( sv[0], SOL_SOCKET, SO_PASSCRED, &on, sizeof(on) ) ||
        setsockopt( sv[0], SOL_SOCKET, SO_PASSPIDFD, &on, sizeof(on) ) ||
        getsockopt( sv[0], SOL_SOCKET, SO_PASSPIDFD, &value, &len ) || !value)
    {
        set_error( STATUS_NOT_SUPPORTED );
        goto failed;
    }
    fcntl( sv[0], F_SETFL, O_NONBLOCK );
    if (!(cap = alloc_object( &launch_cap_ops ))) goto failed;
    cap->token = token;
    cap->job = job ? grab_object( job ) : NULL;
    cap->issuer = issuer;
    cap->one_use = one_use;
    cap->admitted = 0;
    if (!(cap->fd = create_anonymous_fd( &launch_cap_fd_ops, sv[0], &cap->obj, 0 )))
    {
        release_object( cap );
        close( sv[1] );
        return -1;
    }
    set_fd_events( cap->fd, POLLIN );  /* the fd's events hold the reference until launch_cap_end */
    return sv[1];

failed:
    release_object( token );
    close( sv[0] );
    close( sv[1] );
    return -1;
}

/* root's capability (wex-s0-run): LocalSystem, as session 0's programs started from root were; one-use for a
 * program, or (wex-s0-run --unix) as long as the root-started Unix program and its descendants hold it */
int launch_cap_for_root( int one_use )
{
    struct token *token = token_create_service( SERVICE_ACCOUNT_SYSTEM, default_session_id );

    if (!token) return -1;
    if (!token_protect_system( token, 0 ))
    {
        release_object( token );
        set_error( STATUS_NO_MEMORY );
        return -1;
    }
    return launch_cap_create( token, NULL, 0, one_use );
}

/* B238 adds protected processes; until then the protected dialog's image is the one protected kind here */
static int process_is_protected( struct process *process )
{
    return process->wex_dialog_image || process->sysrun_protected;
}

/* ntdll, before it starts a Unix program in session 0: a capability for the program and its descendants */
DECL_HANDLER(get_launch_capability)
{
    struct process *process = current->process;
    struct token *token;
    int fd;

    if (!session0_server)
    {
        set_error( STATUS_NOT_SUPPORTED );  /* other servers keep their master socket */
        return;
    }
    if (process_is_protected( process ) || process->wex_registry_client || !process->token)
    {
        set_error( STATUS_ACCESS_DENIED );
        return;
    }
    /* bound now: later changes of the issuer's token do not reach the programs admitted through it */
    if (!(token = token_duplicate( process->token, TRUE, SecurityAnonymous, NULL, NULL, 0, NULL, 0, 0 ))) return;
    if ((fd = launch_cap_create( token, (struct object *)process->job, process->id, 0 )) == -1) return;
    reply->cookie = 0x5341;
    if (send_client_fd( process, fd, reply->cookie ) == -1) set_error( STATUS_PIPE_DISCONNECTED );
    close( fd );
}
