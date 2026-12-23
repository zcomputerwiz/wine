/*
 * Server-side pipe management
 *
 * Copyright (C) 1998 Alexandre Julliard
 * Copyright (C) 2001 Mike McCormack
 * Copyright 2016 Jacek Caban for CodeWeavers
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
#include <fcntl.h>
#include <string.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>
#include <errno.h>
#include <poll.h>
#include <sys/types.h>
#include <sys/socket.h>

#include "ntstatus.h"
#include "windef.h"
#include "winternl.h"
#include "winioctl.h"
#include "wine/pipe.h"

#include "file.h"
#include "handle.h"
#include "thread.h"
#include "request.h"
#include "security.h"
#include "process.h"
#include "sysrun.h"
#include "user.h"
#include "accounts.h"
#include "session0.h"
#include "unicode.h"
#include "wex_e1lab.h"
#define WEX_CALLER_CONSTANTS_ONLY
#include "wine/wex_caller.h"
#define WEX_ACCOUNTS_CONSTANTS_ONLY
#include "wine/wex_accounts.h"

struct named_pipe;

/* WineExplorer private: immutable identity at client message submission. */
struct pipe_writer
{
    struct process *process;
    struct token   *primary;
    struct luid     token_id;
    struct luid     modified_id;
    int             impersonated;
#ifdef WEX_E1S6_TRANSPORT_TEST
    struct desktop *desktop;
#endif
};

struct pipe_message
{
    struct list          entry;      /* entry in message queue */
    data_size_t          read_pos;   /* already read bytes */
    struct iosb         *iosb;       /* message iosb */
    struct async        *async;      /* async of pending write */
    struct pipe_writer   writer;
};

struct pipe_end
{
    struct object        obj;        /* object header */
    struct fd           *fd;         /* pipe file descriptor */
    unsigned int         flags;      /* pipe flags */
    unsigned int         state;      /* pipe state */
    struct named_pipe   *pipe;
    struct pipe_end     *connection; /* the other end of the pipe */
    process_id_t         client_pid; /* process that created the client */
    unsigned int         client_lease; /* a bridge: the lease of client_pid's block (R6), 0 for a local client */
    unsigned int         client_session; /* its session (a bridge: the session of the server that opened it), or: */
#define PIPE_SESSION_UNKNOWN (~0u)         /* not known (no client yet, no token, a bridge without a session link) */
    process_id_t         server_pid; /* process that created the server */
    unsigned int         server_session; /* its session (a bridged client end: session 0), or PIPE_SESSION_UNKNOWN */
    struct token        *client_token; /* recorded opener token for impersonation and identification */
    struct process      *client_process; /* retained opener, not a later PID lookup */
    struct process      *client_held; /* a server end: its local client's process while client_pid is reported, so
                                       * that the id cannot name another process (it is freed with the process) */
    struct token        *client_primary; /* primary token at open */
    struct luid          client_token_id;
    struct luid          client_modified_id;
    int                  client_impersonated; /* opener had an explicit thread token */
    unsigned int         client_sqos; /* B147: the opener's quality of service (OPEN_SQOS_*); a server end: its client's */
    struct token        *imp_token;  /* B147: what the server impersonates (static: a copy at the open; else as at the
                                      * open or latest write); a server end: its client's latest. client_token stays the
                                      * open-time identity (caller class, FSCTL_WINE_PIPE_GET_CLIENT_TOKEN) */
    struct security_descriptor *bridged_sd; /* B164: a bridged client end's own descriptor (what session 0 granted, to
                                      * everyone); its pipe here, the proxy, is shared by clients granted differently */
    struct pipe_writer   consumed_writer; /* retained before freeing the consumed message */
    unsigned int         binding_reads; /* E1 supports one request read per connection */
    int                  consumed_valid;
    char                *acc_msg;    /* H1 (A3): a reserved accounts instance's last client message, read whole */
    data_size_t          acc_len;
    int                  acc_valid;  /* set by such a read, cleared by any other read and by accounts_forward */
    data_size_t          buffer_size;/* size of buffered data that doesn't block caller */
    struct list          message_queue;
    struct async_queue   read_q;     /* read queue */
    struct async_queue   write_q;    /* write queue */
#ifdef WEX_E1S6_TRANSPORT_TEST
    struct pipe_binding *binding;
#endif
};

struct pipe_server
{
    struct pipe_end      pipe_end;   /* common header for both pipe ends */
    struct list          entry;      /* entry in named pipe listeners list */
    unsigned int         options;    /* pipe options */
    struct async_queue   listen_q;   /* listen queue */
    int                  reserved;   /* WineExplorer H1: an instance of a reserved name, made by LocalSystem in session 0 */
};

struct named_pipe
{
    struct object       obj;         /* object header */
    int                 message_mode;
    unsigned int        sharing;
    unsigned int        maxinstances;
    unsigned int        outsize;
    unsigned int        insize;
    unsigned int        instances;
    timeout_t           timeout;
    struct list         listeners;   /* list of servers listening on this pipe */
    struct async_queue  waiters;     /* list of clients waiting to connect */
    WCHAR              *s0_name;     /* WineExplorer T5.2: a pipe of session 0 (opening it bridges there) */
    data_size_t         s0_len;
    int                 s0_reverse;  /* B284, session 0: s0_name is an ncalrpc endpoint of a linked session's server
                                      * (session0_xpipe.c opens it there) */
    struct process     *creator;     /* B162: the process that made the first instance (it may add instances) */
};

static int creating_pipe;  /* B17: create_named_pipe is looking the name up (an lrpc\ name stays local) */

struct named_pipe_device
{
    struct object       obj;         /* object header */
    struct namespace   *pipes;       /* named pipe namespace */
};

struct named_pipe_device_file
{
    struct object             obj;         /* object header */
    struct fd                *fd;          /* pseudo-fd for ioctls */
    struct named_pipe_device *device;      /* named pipe device */
};

struct named_pipe_init_data
{
    unsigned int   maxinstances;
    unsigned int   outsize;
    unsigned int   insize;
    unsigned int   sharing;
    timeout_t      timeout;
    unsigned int   flags;
};

static void named_pipe_dump( struct object *obj, int verbose );
static bool named_pipe_init( struct object *obj, const void *init_data );
static WCHAR *named_pipe_get_full_name( struct object *obj, data_size_t max, data_size_t *ret_len );
static int named_pipe_link_name( struct object *obj, struct object_name *name, struct object *parent );
static struct object *named_pipe_open_file( struct object *obj, unsigned int access,
                                            unsigned int sharing, unsigned int options );
static void named_pipe_destroy( struct object *obj );

static struct type_descr named_pipe_type =
{
    { NULL, 0 },                /* name */
    STANDARD_RIGHTS_ALL,        /* valid_access */
    {                           /* mapping */
        /* WineExplorer: the file mapping, as on Windows, so that a generic right in a pipe's descriptor (GA for
         * SYSTEM) grants the file rights a client asks for; session 0 checks a bridged client against it */
        FILE_GENERIC_READ,
        FILE_GENERIC_WRITE | FILE_CREATE_PIPE_INSTANCE,
        FILE_GENERIC_EXECUTE,
        FILE_ALL_ACCESS
    }
};

static const struct object_ops named_pipe_ops =
{
    .size          = sizeof(struct named_pipe),
    .type          = &named_pipe_type,
    .dump          = named_pipe_dump,
    .init          = named_pipe_init,
    .get_full_name = named_pipe_get_full_name,
    .link_name     = named_pipe_link_name,
    .open_file     = named_pipe_open_file,
    .destroy       = named_pipe_destroy,
};

/* common server and client pipe end functions */
static void pipe_end_destroy( struct object *obj );
static enum server_fd_type pipe_end_get_fd_type( struct fd *fd );
static struct fd *pipe_end_get_fd( struct object *obj );
static struct security_descriptor *pipe_end_get_sd( struct object *obj );
static int pipe_end_set_sd( struct object *obj, const struct security_descriptor *sd,
                            unsigned int set_info );
static WCHAR *pipe_end_get_full_name( struct object *obj, data_size_t max, data_size_t *len );
static void pipe_end_read( struct fd *fd, struct async *async, file_pos_t pos );
static void pipe_end_write( struct fd *fd, struct async *async_data, file_pos_t pos );
static void pipe_client_capture_token( struct pipe_end *client );
static void pipe_end_flush( struct fd *fd, struct async *async );
static void pipe_end_get_volume_info( struct fd *fd, struct async *async, unsigned int info_class );
static void pipe_end_reselect_async( struct fd *fd, struct async_queue *queue );
static void pipe_end_get_file_info( struct fd *fd, obj_handle_t handle, unsigned int info_class );
static void pipe_end_set_file_info( struct fd *fd, struct async *async, unsigned int info_class );

/* server end functions */
static void pipe_server_dump( struct object *obj, int verbose );
static struct object *pipe_server_lookup_name( struct object *obj, struct unicode_str *name,
                                               unsigned int attr, struct object *root );
static struct object *pipe_server_open_file( struct object *obj, unsigned int access,
                                             unsigned int sharing, unsigned int options );
static void pipe_server_destroy( struct object *obj);
static void pipe_server_ioctl( struct fd *fd, ioctl_code_t code, struct async *async );

static const struct object_ops pipe_server_ops =
{
    .size          = sizeof(struct pipe_server),
    .type          = &file_type,
    .dump          = pipe_server_dump,
    .get_fd        = pipe_end_get_fd,
    .get_sync      = default_fd_get_sync,
    .get_sd        = pipe_end_get_sd,
    .set_sd        = pipe_end_set_sd,
    .get_full_name = pipe_end_get_full_name,
    .lookup_name   = pipe_server_lookup_name,
    .open_file     = pipe_server_open_file,
    .close_handle  = async_close_obj_handle,
    .destroy       = pipe_server_destroy,
};

static const struct fd_ops pipe_server_fd_ops =
{
    .get_fd_type     = pipe_end_get_fd_type,
    .read            = pipe_end_read,
    .write           = pipe_end_write,
    .flush           = pipe_end_flush,
    .get_file_info   = pipe_end_get_file_info,
    .set_file_info   = pipe_end_set_file_info,
    .get_volume_info = pipe_end_get_volume_info,
    .ioctl           = pipe_server_ioctl,
    .reselect_async  = pipe_end_reselect_async,
};

/* client end functions */
static void pipe_client_dump( struct object *obj, int verbose );
static void pipe_client_ioctl( struct fd *fd, ioctl_code_t code, struct async *async );

static const struct object_ops pipe_client_ops =
{
    .size          = sizeof(struct pipe_end),
    .type          = &file_type,
    .dump          = pipe_client_dump,
    .get_fd        = pipe_end_get_fd,
    .get_sync      = default_fd_get_sync,
    .get_sd        = pipe_end_get_sd,
    .set_sd        = pipe_end_set_sd,
    .get_full_name = pipe_end_get_full_name,
    .close_handle  = async_close_obj_handle,
    .destroy       = pipe_end_destroy,
};

static const struct fd_ops pipe_client_fd_ops =
{
    .get_fd_type     = pipe_end_get_fd_type,
    .read            = pipe_end_read,
    .write           = pipe_end_write,
    .flush           = pipe_end_flush,
    .get_file_info   = pipe_end_get_file_info,
    .set_file_info   = pipe_end_set_file_info,
    .get_volume_info = pipe_end_get_volume_info,
    .ioctl           = pipe_client_ioctl,
    .reselect_async  = pipe_end_reselect_async,
};

/* WineExplorer system tier T5.2: a pipe end bridged to another server (below) */
static const struct object_ops pipe_bridge_ops;
static void pipe_bridge_flush( struct pipe_end *end );
static void pipe_bridge_update_events( struct pipe_end *end );
static void pipe_bridge_closed( struct pipe_end *end, unsigned int status );
static int pipe_bridge_has_unacked( struct pipe_end *end );
static void pipe_bridge_note_read( struct pipe_end *peer, data_size_t size );
static int pipe_bridge_frame_started( struct pipe_end *end, const struct pipe_message *message );
static struct object *pipe_bridge_open_remote( struct named_pipe *pipe, unsigned int access, unsigned int options );
static struct object *pipe_bridge_lookup( struct unicode_str *name );
static struct object *pipe_reverse_lookup( struct unicode_str *name );
static int is_lrpc_pipe_name( const WCHAR *name, data_size_t len );

static void named_pipe_device_dump( struct object *obj, int verbose );
static bool named_pipe_device_init( struct object *obj, const void *init_data );
static WCHAR *named_pipe_device_get_full_name( struct object *obj, data_size_t max, data_size_t *len );
static struct object *named_pipe_device_lookup_name( struct object *obj,
    struct unicode_str *name, unsigned int attr, struct object *root );
static struct object *named_pipe_device_open_file( struct object *obj, unsigned int access,
                                                   unsigned int sharing, unsigned int options );
static void named_pipe_device_destroy( struct object *obj );

static const struct object_ops named_pipe_device_ops =
{
    .size          = sizeof(struct named_pipe_device),
    .type          = &device_type,
    .dump          = named_pipe_device_dump,
    .init          = named_pipe_device_init,
    .get_full_name = named_pipe_device_get_full_name,
    .lookup_name   = named_pipe_device_lookup_name,
    .open_file     = named_pipe_device_open_file,
    .destroy       = named_pipe_device_destroy,
};

static void named_pipe_device_file_dump( struct object *obj, int verbose );
static struct fd *named_pipe_device_file_get_fd( struct object *obj );
static WCHAR *named_pipe_device_file_get_full_name( struct object *obj, data_size_t max, data_size_t *len );
static void named_pipe_device_ioctl( struct fd *fd, ioctl_code_t code, struct async *async );
static enum server_fd_type named_pipe_device_file_get_fd_type( struct fd *fd );
static void named_pipe_device_file_destroy( struct object *obj );

static const struct object_ops named_pipe_device_file_ops =
{
    .size          = sizeof(struct named_pipe_device_file),
    .type          = &file_type,
    .dump          = named_pipe_device_file_dump,
    .get_fd        = named_pipe_device_file_get_fd,
    .get_sync      = default_fd_get_sync,
    .get_full_name = named_pipe_device_file_get_full_name,
    .destroy       = named_pipe_device_file_destroy,
};

static const struct fd_ops named_pipe_device_fd_ops =
{
    .get_fd_type   = named_pipe_device_file_get_fd_type,
    .get_file_info = default_fd_get_file_info,
    .set_file_info = default_fd_set_file_info,
    .ioctl         = named_pipe_device_ioctl,
    .queue_async   = default_fd_queue_async,
};

static void named_pipe_dir_dump( struct object *obj, int verbose );
static struct fd *named_pipe_dir_get_fd( struct object *obj );
static WCHAR *named_pipe_dir_get_full_name( struct object *obj, data_size_t max, data_size_t *ret_len );
static void named_pipe_dir_ioctl( struct fd *fd, ioctl_code_t code, struct async *async );
static struct object *named_pipe_dir_lookup_name( struct object *obj, struct unicode_str *name,
                                                  unsigned int attr, struct object *root );
static struct object *named_pipe_dir_open_file( struct object *obj, unsigned int access,
                                                unsigned int sharing, unsigned int options );
static void named_pipe_dir_destroy( struct object *obj );

static const struct object_ops named_pipe_dir_ops =
{
    .size          = sizeof(struct named_pipe_device_file),
    .type          = &file_type,
    .dump          = named_pipe_dir_dump,
    .get_fd        = named_pipe_dir_get_fd,
    .get_sync      = default_fd_get_sync,
    .get_full_name = named_pipe_dir_get_full_name,
    .lookup_name   = named_pipe_dir_lookup_name,
    .open_file     = named_pipe_dir_open_file,
    .destroy       = named_pipe_dir_destroy,
};

static const struct fd_ops named_pipe_dir_fd_ops =
{
    .get_file_info = default_fd_get_file_info,
    .set_file_info = default_fd_set_file_info,
    .ioctl         = named_pipe_dir_ioctl,
    .queue_async   = default_fd_queue_async,
};

static void named_pipe_dump( struct object *obj, int verbose )
{
    fputs( "Named pipe\n", stderr );
}

static bool named_pipe_init( struct object *obj, const void *init_data )
{
    struct named_pipe *pipe = (struct named_pipe *)obj;
    const struct named_pipe_init_data *data = init_data;

    pipe->instances    = 0;
    pipe->insize       = data->insize;
    pipe->outsize      = data->outsize;
    pipe->maxinstances = data->maxinstances;
    pipe->timeout      = data->timeout;
    pipe->message_mode = (data->flags & NAMED_PIPE_MESSAGE_STREAM_WRITE) != 0;
    pipe->sharing      = data->sharing;
    pipe->s0_name      = NULL;
    pipe->s0_len       = 0;
    pipe->creator      = NULL;
    init_async_queue( &pipe->waiters );
    list_init( &pipe->listeners );
    return true;
}

static WCHAR *named_pipe_get_full_name( struct object *obj, data_size_t max, data_size_t *ret_len )
{
    WCHAR *ret;

    if (!(ret = default_get_full_name( obj, max, ret_len )))
        set_error( STATUS_OBJECT_PATH_INVALID );
    else if (*ret_len > max)
        set_error( STATUS_BUFFER_OVERFLOW );
    return ret;
}

static void pipe_server_dump( struct object *obj, int verbose )
{
    struct pipe_server *server = (struct pipe_server *) obj;
    assert( obj->ops == &pipe_server_ops );
    fprintf( stderr, "Named pipe server pipe=%p state=%d\n", server->pipe_end.pipe,
             server->pipe_end.state );
}

static void pipe_client_dump( struct object *obj, int verbose )
{
    struct pipe_end *client = (struct pipe_end *) obj;
    assert( obj->ops == &pipe_client_ops );
    fprintf( stderr, "Named pipe client server=%p\n", client->connection );
}

static void named_pipe_destroy( struct object *obj)
{
    struct named_pipe *pipe = (struct named_pipe *) obj;

    assert( list_empty( &pipe->listeners ) );
    assert( !pipe->instances );
    free_async_queue( &pipe->waiters );
    free( pipe->s0_name );
    if (pipe->creator) release_object( pipe->creator );
}

static struct fd *pipe_end_get_fd( struct object *obj )
{
    struct pipe_end *pipe_end = (struct pipe_end *) obj;
    return (struct fd *) grab_object( pipe_end->fd );
}


static void clear_pipe_writer( struct pipe_writer *writer )
{
#ifdef WEX_E1S6_TRANSPORT_TEST
    if (writer->desktop) release_object( writer->desktop );
#endif
    if (writer->primary) release_object( writer->primary );
    if (writer->process) release_object( writer->process );
    memset( writer, 0, sizeof(*writer) );
}

static struct pipe_message *queue_message( struct pipe_end *pipe_end, struct iosb *iosb )
{
    struct pipe_message *message;

    if (!(message = mem_alloc( sizeof(*message) ))) return NULL;
    message->iosb = (struct iosb *)grab_object( iosb );
    message->async = NULL;
    message->read_pos = 0;
    memset( &message->writer, 0, sizeof(message->writer) );
    /* Both write and transceive submit here, while current is still the writer.
     * Only client-to-server messages on connections with opener retention need this. */
    if (pipe_end->connection && pipe_end->connection->client_process)
    {
        message->writer.process = (struct process *)grab_object( current->process );
        message->writer.impersonated = (current->token != NULL);
        if (current->process->token)
        {
            message->writer.primary = (struct token *)grab_object( current->process->token );
            token_get_ids( message->writer.primary, &message->writer.token_id, &message->writer.modified_id );
        }
#ifdef WEX_E1S6_TRANSPORT_TEST
        message->writer.desktop = get_thread_desktop_quiet( current );
#endif
    }
    list_add_tail( &pipe_end->message_queue, &message->entry );
    return message;
}

static void wake_message( struct pipe_message *message, data_size_t result )
{
    struct async *async = message->async;

    message->async = NULL;
    if (!async) return;

    async_request_complete( async, STATUS_SUCCESS, result, 0, NULL );
    release_object( async );
}

static void free_message( struct pipe_message *message )
{
    list_remove( &message->entry );
    if (message->iosb) release_object( message->iosb );
    clear_pipe_writer( &message->writer );
    free( message );
}

static void pipe_end_disconnect( struct pipe_end *pipe_end, unsigned int status )
{
    struct pipe_end *connection = pipe_end->connection;
    struct pipe_message *message, *next;
    struct async *async;

    pipe_end->connection = NULL;
#ifdef WEX_E1S6_TRANSPORT_TEST
    e1lab_pipe_binding_free( pipe_end->binding );
    pipe_end->binding = NULL;
#endif
    clear_pipe_writer( &pipe_end->consumed_writer );
    pipe_end->consumed_valid = 0;
    pipe_end->binding_reads = 0;
    free( pipe_end->acc_msg );
    pipe_end->acc_msg = NULL;
    pipe_end->acc_len = 0;
    pipe_end->acc_valid = 0;
    if (pipe_end->client_primary) release_object( pipe_end->client_primary );
    if (pipe_end->client_process) release_object( pipe_end->client_process );
    pipe_end->client_primary = NULL;
    pipe_end->client_process = NULL;
    /* the client's id and session are reported until the server disconnects it, also once the other end closed (the
     * closing state), as on Windows (kernel32:pipe); a local client's process is held as long, so its id cannot be
     * reused meanwhile. A bridged client's id goes with the connection as before: its lease guards only the block,
     * and another process of the same server could get the id once the client has exited. Its session stays until
     * the disconnect, as a local client's: it names no process */
    if (status == STATUS_PIPE_DISCONNECTED || pipe_end->client_lease)
    {
        pipe_end->client_pid = 0;
        pipe_end->client_lease = 0;
        if (status == STATUS_PIPE_DISCONNECTED) pipe_end->client_session = PIPE_SESSION_UNKNOWN;
        if (pipe_end->client_held) release_object( pipe_end->client_held );
        pipe_end->client_held = NULL;
    }

    pipe_end->state = status == STATUS_PIPE_DISCONNECTED
        ? FILE_PIPE_DISCONNECTED_STATE : FILE_PIPE_CLOSING_STATE;
    if (pipe_end->fd) fd_async_wake_up( pipe_end->fd, ASYNC_TYPE_WAIT, status );
    async_wake_up( &pipe_end->read_q, status );
    LIST_FOR_EACH_ENTRY_SAFE( message, next, &pipe_end->message_queue, struct pipe_message, entry )
    {
        async = message->async;
        clear_pipe_writer( &message->writer );
        if (async || status == STATUS_PIPE_DISCONNECTED) free_message( message );
        if (!async) continue;
        async_terminate( async, status );
        release_object( async );
    }
    if (pipe_end->fd && status == STATUS_PIPE_DISCONNECTED) set_fd_signaled( pipe_end->fd, 0 );

    if (connection)
    {
        connection->connection = NULL;
        pipe_end_disconnect( connection, status );
    }
    /* last: a bridge drops its own reference here, which can free it */
    if (pipe_end->obj.ops == &pipe_bridge_ops) pipe_bridge_closed( pipe_end, status );
}

static void pipe_end_destroy( struct object *obj )
{
    struct pipe_end *pipe_end = (struct pipe_end *)obj;
    struct pipe_message *message;

    pipe_end_disconnect( pipe_end, STATUS_PIPE_BROKEN );
#ifdef WEX_E1S6_TRANSPORT_TEST
    e1lab_pipe_binding_free( pipe_end->binding );
    pipe_end->binding = NULL;
#endif

    while (!list_empty( &pipe_end->message_queue ))
    {
        message = LIST_ENTRY( list_head(&pipe_end->message_queue), struct pipe_message, entry );
        assert( !message->async );
        free_message( message );
    }

    free_async_queue( &pipe_end->read_q );
    free_async_queue( &pipe_end->write_q );
    if (pipe_end->fd) release_object( pipe_end->fd );
    if (pipe_end->pipe) release_object( pipe_end->pipe );
    if (pipe_end->client_token) release_object( pipe_end->client_token );
    if (pipe_end->imp_token) release_object( pipe_end->imp_token );
    if (pipe_end->client_held) release_object( pipe_end->client_held );
    free( pipe_end->bridged_sd );
}

static struct object *pipe_server_lookup_name( struct object *obj, struct unicode_str *name,
                                               unsigned int attr, struct object *root )
{
    if (name && name->len)
        set_error( STATUS_OBJECT_NAME_INVALID );

    return NULL;
}

static struct object *pipe_server_open_file( struct object *obj, unsigned int access,
                                             unsigned int sharing, unsigned int options )
{
    struct pipe_server *server = (struct pipe_server *)obj;

    return named_pipe_open_file(  &server->pipe_end.pipe->obj, access, sharing, options );
}

static void pipe_server_destroy( struct object *obj )
{
    struct pipe_server *server = (struct pipe_server *)obj;
    struct named_pipe *pipe = server->pipe_end.pipe;

    assert( obj->ops == &pipe_server_ops );

    assert( pipe->instances );
    if (!--pipe->instances) unlink_named_object( &pipe->obj );
    if (server->pipe_end.state == FILE_PIPE_LISTENING_STATE)
        list_remove( &server->entry );

    free_async_queue( &server->listen_q );
    pipe_end_destroy( obj );
}

static void named_pipe_device_dump( struct object *obj, int verbose )
{
    fputs( "Named pipe device\n", stderr );
}

static bool named_pipe_device_init( struct object *obj, const void *init_data )
{
    struct named_pipe_device *device = (struct named_pipe_device *)obj;

    return !!(device->pipes = create_namespace( 7 ));
}

static WCHAR *named_pipe_device_get_full_name( struct object *obj, data_size_t max, data_size_t *len )
{
    WCHAR *ret = default_get_full_name( obj, max, len );
    if (*len > max) set_error( STATUS_BUFFER_OVERFLOW );
    return ret;
}

static struct object *named_pipe_device_lookup_name( struct object *obj, struct unicode_str *name,
                                                     unsigned int attr, struct object *root )
{
    struct named_pipe_device *device = (struct named_pipe_device*)obj;
    struct object *found;

    assert( obj->ops == &named_pipe_device_ops );
    assert( device->pipes );

    if (!name) return NULL;  /* open the device itself */
    if (!name->len && name->str)
    {
        /* open the root directory */
        struct named_pipe_device_file *dir = alloc_object( &named_pipe_dir_ops );

        if (!dir) return NULL;

        dir->fd = NULL;  /* defer alloc_pseudo_fd() until after we have options */
        dir->device = (struct named_pipe_device *)grab_object( obj );

        return &dir->obj;
    }

    if ((found = find_object( device->pipes, *name, attr | OBJ_CASE_INSENSITIVE )))
        name->len = 0;
    else if (session0_client && (found = pipe_bridge_lookup( name )))
        name->len = 0;
    else if (session0_server && (found = pipe_reverse_lookup( name )))  /* B284 */
        name->len = 0;

    return found;
}

static struct object *named_pipe_device_open_file( struct object *obj, unsigned int access,
                                                   unsigned int sharing, unsigned int options )
{
    struct named_pipe_device_file *file;

    if (!(file = alloc_object( &named_pipe_device_file_ops ))) return NULL;
    file->device = (struct named_pipe_device *)grab_object( obj );
    if (!(file->fd = alloc_pseudo_fd( &named_pipe_device_fd_ops, obj, options )))
    {
        release_object( file );
        return NULL;
    }
    allow_fd_caching( file->fd );
    return &file->obj;
}

static void named_pipe_device_destroy( struct object *obj )
{
    struct named_pipe_device *device = (struct named_pipe_device*)obj;
    assert( obj->ops == &named_pipe_device_ops );
    free( device->pipes );
}

struct object *create_named_pipe_device( struct object *root, struct unicode_str name,
                                         unsigned int attr, const struct security_descriptor *sd )
{
    struct object_params params = { .ops = &named_pipe_device_ops, .root = root,
                                    .name = name, .attr = attr, .sd = sd };

    return create_named_object( &params );
}

static void named_pipe_device_file_dump( struct object *obj, int verbose )
{
    struct named_pipe_device_file *file = (struct named_pipe_device_file *)obj;

    fprintf( stderr, "File on named pipe device %p\n", file->device );
}

static struct fd *named_pipe_device_file_get_fd( struct object *obj )
{
    struct named_pipe_device_file *file = (struct named_pipe_device_file *)obj;
    return (struct fd *)grab_object( file->fd );
}

static WCHAR *named_pipe_device_file_get_full_name( struct object *obj, data_size_t max, data_size_t *len )
{
    struct named_pipe_device_file *file = (struct named_pipe_device_file *)obj;
    return named_pipe_device_get_full_name( &file->device->obj, max, len );
}

static enum server_fd_type named_pipe_device_file_get_fd_type( struct fd *fd )
{
    return FD_TYPE_DEVICE;
}

static void named_pipe_device_file_destroy( struct object *obj )
{
    struct named_pipe_device_file *file = (struct named_pipe_device_file*)obj;
    assert( obj->ops == &named_pipe_device_file_ops );
    if (file->fd) release_object( file->fd );
    release_object( file->device );
}

static void named_pipe_dir_dump( struct object *obj, int verbose )
{
    struct named_pipe_device_file *dir = (struct named_pipe_device_file *)obj;

    fprintf( stderr, "Root directory of named pipe device %p\n", dir->device );
}

static struct fd *named_pipe_dir_get_fd( struct object *obj )
{
    struct named_pipe_device_file *dir = (struct named_pipe_device_file *)obj;
    return (struct fd *)grab_object( dir->fd );
}

static WCHAR *named_pipe_dir_get_full_name( struct object *obj, data_size_t max, data_size_t *ret_len )
{
    struct named_pipe_device_file *dir = (struct named_pipe_device_file *)obj;
    data_size_t len;
    WCHAR *device_name, *ret;

    device_name = named_pipe_device_get_full_name( &dir->device->obj, max, &len );
    if (!device_name) return NULL;

    len += sizeof(WCHAR);
    ret = realloc(device_name, len);
    if (!ret)
    {
        free(device_name);
        return NULL;
    }
    ret[len / sizeof(WCHAR) - 1] = '\\';

    if (len > max) set_error( STATUS_BUFFER_OVERFLOW );
    *ret_len = len;
    return ret;
}

static struct object *named_pipe_dir_lookup_name( struct object *obj, struct unicode_str *name,
                                                  unsigned int attr, struct object *root )
{
    struct named_pipe_device_file *dir = (struct named_pipe_device_file *)obj;
    if (!name || !name->len) return NULL;  /* open the directory itself */
    return named_pipe_device_lookup_name( &dir->device->obj, name, attr, root );
}

static struct object *named_pipe_dir_open_file( struct object *obj, unsigned int access,
                                                unsigned int sharing, unsigned int options )
{
    struct named_pipe_device_file *dir = (struct named_pipe_device_file *)obj;

    if (dir->fd)
    {
        /* Trying to open by (already opened) file object */
        set_error( STATUS_OBJECT_TYPE_MISMATCH );
        return NULL;
    }

    /* Turn this "proto-object" into an actual file object */

    if (!(dir->fd = alloc_pseudo_fd( &named_pipe_dir_fd_ops, obj, options )))
        return NULL;

    allow_fd_caching( dir->fd );
    return grab_object( obj );
}

static void named_pipe_dir_destroy( struct object *obj )
{
    struct named_pipe_device_file *file = (struct named_pipe_device_file *)obj;
    assert( obj->ops == &named_pipe_dir_ops );
    if (file->fd) release_object( file->fd );
    release_object( file->device );
}

static void pipe_end_flush( struct fd *fd, struct async *async )
{
    struct pipe_end *pipe_end = get_fd_user( fd );

    if (!pipe_end->pipe)
    {
        set_error( STATUS_PIPE_DISCONNECTED );
        return;
    }

    if (pipe_end->connection && (!list_empty( &pipe_end->connection->message_queue ) ||
                                 pipe_bridge_has_unacked( pipe_end->connection )))
    {
        fd_queue_async( pipe_end->fd, async, ASYNC_TYPE_WAIT );
        set_error( STATUS_PENDING );
    }
}

static data_size_t pipe_end_get_avail( struct pipe_end *pipe_end )
{
    struct pipe_message *message;
    data_size_t avail = 0;

    LIST_FOR_EACH_ENTRY( message, &pipe_end->message_queue, struct pipe_message, entry )
        avail += message->iosb->in_size - message->read_pos;

    return avail;
}

static void pipe_end_get_file_info( struct fd *fd, obj_handle_t handle, unsigned int info_class )
{
    struct pipe_end *pipe_end = get_fd_user( fd );
    struct named_pipe *pipe = pipe_end->pipe;

    switch (info_class)
    {
    case FileNameInformation:
        {
            FILE_NAME_INFORMATION *name_info;
            data_size_t name_len, reply_size;
            const WCHAR *name;

            if (get_reply_max_size() < sizeof(*name_info))
            {
                set_error( STATUS_INFO_LENGTH_MISMATCH );
                return;
            }

            /* FIXME: We should be able to return on unlinked pipe */
            if (!pipe || !(name = get_object_name( &pipe->obj, &name_len )))
            {
                set_error( STATUS_PIPE_DISCONNECTED );
                return;
            }

            reply_size = offsetof( FILE_NAME_INFORMATION, FileName[name_len/sizeof(WCHAR) + 1] );
            if (reply_size > get_reply_max_size())
            {
                reply_size = get_reply_max_size();
                set_error( STATUS_BUFFER_OVERFLOW );
            }

            if (!(name_info = set_reply_data_size( reply_size ))) return;
            name_info->FileNameLength = name_len + sizeof(WCHAR);
            name_info->FileName[0] = '\\';
            reply_size -= offsetof( FILE_NAME_INFORMATION, FileName[1] );
            if (reply_size) memcpy( &name_info->FileName[1], name, reply_size );
            break;
        }
    case FilePipeInformation:
    {
            FILE_PIPE_INFORMATION *pipe_info;

            if (!(get_handle_access( current->process, handle) & FILE_READ_ATTRIBUTES))
            {
                set_error( STATUS_ACCESS_DENIED );
                return;
            }

            if (get_reply_max_size() < sizeof(*pipe_info))
            {
                set_error( STATUS_INFO_LENGTH_MISMATCH );
                return;
            }

            if (!pipe)
            {
                set_error( STATUS_PIPE_DISCONNECTED );
                return;
            }

            if (!(pipe_info = set_reply_data_size( sizeof(*pipe_info) ))) return;
            pipe_info->ReadMode       = (pipe_end->flags & NAMED_PIPE_MESSAGE_STREAM_READ)
                ? FILE_PIPE_MESSAGE_MODE : FILE_PIPE_BYTE_STREAM_MODE;
            pipe_info->CompletionMode = (pipe_end->flags & NAMED_PIPE_NONBLOCKING_MODE)
                ? FILE_PIPE_COMPLETE_OPERATION : FILE_PIPE_QUEUE_OPERATION;
            break;
        }
    case FilePipeLocalInformation:
        {
            FILE_PIPE_LOCAL_INFORMATION *pipe_info;

            if (!(get_handle_access( current->process, handle) & FILE_READ_ATTRIBUTES))
            {
                set_error( STATUS_ACCESS_DENIED );
                return;
            }

            if (get_reply_max_size() < sizeof(*pipe_info))
            {
                set_error( STATUS_INFO_LENGTH_MISMATCH );
                return;
            }

            if (!pipe)
            {
                set_error( STATUS_PIPE_DISCONNECTED );
                return;
            }

            if (!(pipe_info = set_reply_data_size( sizeof(*pipe_info) ))) return;
            pipe_info->NamedPipeType = pipe->message_mode;
            switch (pipe->sharing)
            {
            case FILE_SHARE_READ:
                pipe_info->NamedPipeConfiguration = FILE_PIPE_OUTBOUND;
                break;
            case FILE_SHARE_WRITE:
                pipe_info->NamedPipeConfiguration = FILE_PIPE_INBOUND;
                break;
            case FILE_SHARE_READ | FILE_SHARE_WRITE:
                pipe_info->NamedPipeConfiguration = FILE_PIPE_FULL_DUPLEX;
                break;
            }
            pipe_info->MaximumInstances    = pipe->maxinstances;
            pipe_info->CurrentInstances    = pipe->instances;
            pipe_info->InboundQuota        = pipe->insize;

            pipe_info->ReadDataAvailable   = pipe_end_get_avail( pipe_end );

            pipe_info->OutboundQuota       = pipe->outsize;
            pipe_info->NamedPipeState      = pipe_end->state;
            pipe_info->NamedPipeEnd        = pipe_end->obj.ops == &pipe_server_ops
                ? FILE_PIPE_SERVER_END : FILE_PIPE_CLIENT_END;

            pipe_info->WriteQuotaAvailable = pipe_info->NamedPipeEnd == FILE_PIPE_CLIENT_END
                ? pipe_info->InboundQuota : pipe_info->OutboundQuota;
                /* FIXME: Needs to be reduced by ReadDataAvailable at the other end of the pipe. */
            break;
        }
    case FileStandardInformation:
        {
            FILE_STANDARD_INFORMATION *std_info;

            if (!(get_handle_access( current->process, handle) & FILE_READ_ATTRIBUTES))
            {
                set_error( STATUS_ACCESS_DENIED );
                return;
            }

            if (get_reply_max_size() < sizeof(*std_info))
            {
                set_error( STATUS_INFO_LENGTH_MISMATCH );
                return;
            }

            if (!pipe)
            {
                set_error( STATUS_PIPE_DISCONNECTED );
                return;
            }

            if (!(std_info = set_reply_data_size( sizeof(*std_info) ))) return;
            std_info->AllocationSize.QuadPart = pipe->outsize + pipe->insize;
            std_info->EndOfFile.QuadPart      = pipe_end_get_avail( pipe_end );
            std_info->NumberOfLinks           = 1; /* FIXME */
            std_info->DeletePending           = 0; /* FIXME */
            std_info->Directory               = 0;
            break;
        }
    default:
        default_fd_get_file_info( fd, handle, info_class );
    }
}

static void pipe_end_set_file_info( struct fd *fd, struct async *async, unsigned int info_class )
{
    struct pipe_end *pipe_end = get_fd_user( fd );

    switch (info_class)
    {
    case FilePipeInformation:
        {
            const FILE_PIPE_INFORMATION *info = get_req_data();

            if (get_req_data_size() < sizeof(*info))
            {
                set_error( STATUS_INFO_LENGTH_MISMATCH );
            }
            else if ((info->CompletionMode | info->ReadMode) & ~1)
            {
                set_error( STATUS_INVALID_PARAMETER );
            }
            else if (!pipe_end->pipe)
            {
                set_error( STATUS_PIPE_DISCONNECTED );
            }
            else if (info->ReadMode && !pipe_end->pipe->message_mode)
            {
                set_error( STATUS_INVALID_PARAMETER );
            }
            else
            {
                pipe_end->flags = (info->CompletionMode ? NAMED_PIPE_NONBLOCKING_MODE    : 0) |
                                  (info->ReadMode       ? NAMED_PIPE_MESSAGE_STREAM_READ : 0);
            }
        }
        break;

    default:
        default_fd_set_file_info( fd, async, info_class );
    }
}

static struct security_descriptor *pipe_end_get_sd( struct object *obj )
{
    struct pipe_end *pipe_end = (struct pipe_end *) obj;
    if (pipe_end->bridged_sd) return pipe_end->bridged_sd;  /* B164 (a deviation: Windows shows the server pipe's) */
    if (pipe_end->pipe) return pipe_end->pipe->obj.sd;
    set_error( STATUS_PIPE_DISCONNECTED );
    return NULL;
}

/* B159: the descriptor a local client end's handles are checked against, its pipe's (the end has none of its own),
 * so that a handle's granted access, MAXIMUM_ALLOWED included, is what the pipe's descriptor grants */
struct security_descriptor *pipe_client_sd( struct object *obj )
{
    struct pipe_end *pipe_end = (struct pipe_end *)obj;

    if (obj->ops != &pipe_client_ops || !pipe_end->pipe) return NULL;
    if (pipe_end->bridged_sd) return pipe_end->bridged_sd;  /* B164: what session 0 granted this client */
    return pipe_end->pipe->obj.sd;
}

static int pipe_end_set_sd( struct object *obj, const struct security_descriptor *sd,
                            unsigned int set_info )
{
    struct pipe_end *pipe_end = (struct pipe_end *) obj;
    /* B164: it could only change the proxy here, never session 0's pipe (a deviation, STOCK_CHANGES) */
    if (pipe_end->bridged_sd) return proxy_set_sd( obj, sd, set_info );
    if (pipe_end->pipe) return default_set_sd( &pipe_end->pipe->obj, sd, set_info );
    set_error( STATUS_PIPE_DISCONNECTED );
    return 0;
}

static WCHAR *pipe_end_get_full_name( struct object *obj, data_size_t max, data_size_t *len )
{
    struct pipe_end *pipe_end = (struct pipe_end *) obj;
    return named_pipe_get_full_name( &pipe_end->pipe->obj, max, len );
}

static void pipe_end_get_volume_info( struct fd *fd, struct async *async, unsigned int info_class )
{
    switch (info_class)
    {
    case FileFsDeviceInformation:
        {
            static const FILE_FS_DEVICE_INFORMATION device_info =
            {
                FILE_DEVICE_NAMED_PIPE,
                FILE_DEVICE_ALLOW_APPCONTAINER_TRAVERSAL
            };
            if (get_reply_max_size() >= sizeof(device_info))
                set_reply_data( &device_info, sizeof(device_info) );
            else
                set_error( STATUS_BUFFER_TOO_SMALL );
            break;
        }
    default:
        set_error( STATUS_NOT_IMPLEMENTED );
    }
}

/* A subsequent read supersedes this record even if it is cancelled or fails.
 * Partial/mixed reads cannot be repaired by reading the remaining bytes later. */
static void begin_binding_read( struct pipe_end *pipe_end )
{
    if (!pipe_end->connection || !pipe_end->connection->client_process) return;
    clear_pipe_writer( &pipe_end->consumed_writer );
    pipe_end->consumed_valid = 0;
    if (pipe_end->binding_reads < 2) pipe_end->binding_reads++;
}

static void retain_consumed_writer( struct pipe_end *pipe_end, struct pipe_message *message,
                                    unsigned int status, data_size_t size )
{
    if (pipe_end->binding_reads != 1 || status != STATUS_SUCCESS ||
        !(pipe_end->flags & NAMED_PIPE_MESSAGE_STREAM_READ) || message->read_pos ||
        size != message->iosb->in_size || !message->writer.process || !message->writer.primary) return;

    pipe_end->consumed_writer = message->writer;
    memset( &message->writer, 0, sizeof(message->writer) );
    pipe_end->consumed_valid = 1;
}

/* H1 (the reviewer's A3): a reserved accounts instance keeps the client message its service last read, when that read
 * took one whole message in message mode; any other read forgets it. accounts_forward sends only those bytes. */
static void accounts_record_read( struct pipe_end *pipe_end, struct pipe_message *message, unsigned int status,
                                  data_size_t size )
{
    if (pipe_end->obj.ops != &pipe_server_ops || !((struct pipe_server *)pipe_end)->reserved) return;
    free( pipe_end->acc_msg );
    pipe_end->acc_msg = NULL;
    pipe_end->acc_len = 0;
    pipe_end->acc_valid = 0;
    if (status != STATUS_SUCCESS || !(pipe_end->flags & NAMED_PIPE_MESSAGE_STREAM_READ) || message->read_pos ||
        size != message->iosb->in_size || size > WEX_ACCOUNTS_MAX_FRAME) return;
    if (size && !(pipe_end->acc_msg = memdup( message->iosb->in_data, size ))) return;
    pipe_end->acc_len = size;
    pipe_end->acc_valid = 1;
}

static void message_queue_read( struct pipe_end *pipe_end, struct async *async )
{
    struct iosb *iosb = async_get_iosb( async );
    unsigned int status = STATUS_SUCCESS;
    struct pipe_message *message;
    data_size_t out_size;

    if (pipe_end->flags & NAMED_PIPE_MESSAGE_STREAM_READ)
    {
        message = LIST_ENTRY( list_head(&pipe_end->message_queue), struct pipe_message, entry );
        out_size = min( iosb->out_size, message->iosb->in_size - message->read_pos );

        if (message->read_pos + out_size < message->iosb->in_size)
            status = STATUS_BUFFER_OVERFLOW;
    }
    else
    {
        data_size_t avail = 0;
        LIST_FOR_EACH_ENTRY( message, &pipe_end->message_queue, struct pipe_message, entry )
        {
            avail += message->iosb->in_size - message->read_pos;
            if (avail >= iosb->out_size) break;
        }
        out_size = min( iosb->out_size, avail );
    }

    message = LIST_ENTRY( list_head(&pipe_end->message_queue), struct pipe_message, entry );
    if (!message->read_pos && message->iosb->in_size == iosb->out_size) /* fast path */
    {
        retain_consumed_writer( pipe_end, message, status, out_size );
        accounts_record_read( pipe_end, message, status, out_size );
        async_request_complete( async, status, out_size, out_size, message->iosb->in_data );
        message->iosb->in_data = NULL;
        wake_message( message, message->iosb->in_size );
        pipe_bridge_note_read( pipe_end, message->iosb->in_size );
        free_message( message );
    }
    else
    {
        data_size_t write_pos = 0, writing;
        char *buf = NULL;

        if (out_size && !(buf = malloc( out_size )))
        {
            async_terminate( async, STATUS_NO_MEMORY );
            release_object( iosb );
            return;
        }

        do
        {
            message = LIST_ENTRY( list_head(&pipe_end->message_queue), struct pipe_message, entry );
            if (!write_pos)
            {
                retain_consumed_writer( pipe_end, message, status, out_size );
                accounts_record_read( pipe_end, message, status, out_size );
            }
            writing = min( out_size - write_pos, message->iosb->in_size - message->read_pos );
            if (writing) memcpy( buf + write_pos, (const char *)message->iosb->in_data + message->read_pos, writing );
            write_pos += writing;
            message->read_pos += writing;
            if (message->read_pos == message->iosb->in_size)
            {
                wake_message(message, message->iosb->in_size);
                pipe_bridge_note_read( pipe_end, message->iosb->in_size );
                free_message(message);
            }
        } while (write_pos < out_size);

        async_request_complete( async, status, out_size, out_size, buf );
    }

    release_object( iosb );
}

/* We call async_terminate in our reselect implementation, which causes recursive reselect.
 * We're not interested in such reselect calls, so we ignore them. */
static int ignore_reselect;

static void reselect_write_queue( struct pipe_end *pipe_end );

static void reselect_read_queue( struct pipe_end *pipe_end, int reselect_write )
{
    struct async *async;

    /* a bridge's reader is the other server: what is queued for it is sent there */
    if (pipe_end->obj.ops == &pipe_bridge_ops)
    {
        pipe_bridge_flush( pipe_end );
        return;
    }
    ignore_reselect = 1;
    while (!list_empty( &pipe_end->message_queue ) && (async = find_pending_async( &pipe_end->read_q )))
    {
        message_queue_read( pipe_end, async );
        release_object( async );
        reselect_write = 1;
    }
    ignore_reselect = 0;

    if (pipe_end->connection)
    {
        if (list_empty( &pipe_end->message_queue ))
            fd_async_wake_up( pipe_end->connection->fd, ASYNC_TYPE_WAIT, STATUS_SUCCESS );
        else if (reselect_write)
            reselect_write_queue( pipe_end->connection );
        /* a bridge sends acknowledgements for what was just read and updates its poll events */
        if (pipe_end->connection && pipe_end->connection->obj.ops == &pipe_bridge_ops)
            pipe_bridge_flush( pipe_end->connection );
    }
}

static void reselect_write_queue( struct pipe_end *pipe_end )
{
    struct pipe_message *message, *next;
    struct pipe_end *reader = pipe_end->connection;
    data_size_t avail = 0;

    if (!reader) return;

    ignore_reselect = 1;

    LIST_FOR_EACH_ENTRY_SAFE( message, next, &reader->message_queue, struct pipe_message, entry )
    {
        /* a message whose frame is partly on a bridge's socket is sent to its end, or the other server would read the
         * next one as its rest: it stays at the head of the queue without its async, and its rest still counts */
        int frame_started = pipe_bridge_frame_started( reader, message );

        if (message->async && message->iosb->status != STATUS_PENDING)
        {
            release_object( message->async );
            message->async = NULL;
            if (!frame_started) free_message( message );
            else avail += message->iosb->in_size - message->read_pos;
        }
        else
        {
            avail += message->iosb->in_size - message->read_pos;
            if (message->async && (avail <= reader->buffer_size || !message->iosb->in_size))
            {
                wake_message( message, message->iosb->in_size );
            }
            else if (message->async && (pipe_end->flags & NAMED_PIPE_NONBLOCKING_MODE))
            {
                /* N1: a started bridge frame finishes whole, so report in_size or the writer resends the rest */
                wake_message( message, frame_started ? message->iosb->in_size : message->read_pos );
                if (!frame_started) free_message( message );
            }
        }
    }

    ignore_reselect = 0;
    reselect_read_queue( reader, 0 );
}

static void pipe_end_read( struct fd *fd, struct async *async, file_pos_t pos )
{
    struct pipe_end *pipe_end = get_fd_user( fd );

    switch (pipe_end->state)
    {
    case FILE_PIPE_CONNECTED_STATE:
        if ((pipe_end->flags & NAMED_PIPE_NONBLOCKING_MODE) && list_empty( &pipe_end->message_queue ))
        {
            set_error( STATUS_PIPE_EMPTY );
            return;
        }
        break;
    case FILE_PIPE_DISCONNECTED_STATE:
        set_error( STATUS_PIPE_DISCONNECTED );
        return;
    case FILE_PIPE_LISTENING_STATE:
        set_error( STATUS_PIPE_LISTENING );
        return;
    case FILE_PIPE_CLOSING_STATE:
        if (!list_empty( &pipe_end->message_queue )) break;
        set_error( STATUS_PIPE_BROKEN );
        return;
    }

    begin_binding_read( pipe_end );
    queue_async( &pipe_end->read_q, async );
    reselect_read_queue( pipe_end, 0 );
    set_error( STATUS_PENDING );
}

static void pipe_end_write( struct fd *fd, struct async *async, file_pos_t pos )
{
    struct pipe_end *pipe_end = get_fd_user( fd );
    struct pipe_message *message;
    struct iosb *iosb;

    /* B147: a client is seen as it is when it writes (dynamic tracking, or no quality of service). A thread
     * impersonating below impersonation level has no context to give: the write fails, as on Windows (measured) */
    if (pipe_end->obj.ops == &pipe_client_ops && pipe_end->state == FILE_PIPE_CONNECTED_STATE &&
        (!(pipe_end->client_sqos & OPEN_SQOS_PRESENT) || (pipe_end->client_sqos & OPEN_SQOS_DYNAMIC)))
    {
        if (token_below_impersonation( current->token ))
        {
            set_error( STATUS_BAD_IMPERSONATION_LEVEL );
            return;
        }
        pipe_client_capture_token( pipe_end );
    }

    switch (pipe_end->state)
    {
    case FILE_PIPE_CONNECTED_STATE:
        break;
    case FILE_PIPE_DISCONNECTED_STATE:
        set_error( STATUS_PIPE_DISCONNECTED );
        return;
    case FILE_PIPE_LISTENING_STATE:
        set_error( STATUS_PIPE_LISTENING );
        return;
    case FILE_PIPE_CLOSING_STATE:
        set_error( STATUS_PIPE_CLOSING );
        return;
    }

    if (!pipe_end->pipe->message_mode && !get_req_data_size()) return;

    iosb = async_get_iosb( async );
    message = queue_message( pipe_end->connection, iosb );
    release_object( iosb );
    if (!message) return;

    message->async = (struct async *)grab_object( async );
    queue_async( &pipe_end->write_q, async );
    reselect_read_queue( pipe_end->connection, 1 );
    set_error( STATUS_PENDING );
}

static void pipe_end_reselect_async( struct fd *fd, struct async_queue *queue )
{
    struct pipe_end *pipe_end = get_fd_user( fd );

    if (ignore_reselect) return;

    if (&pipe_end->write_q == queue)
        reselect_write_queue( pipe_end );
    else if (&pipe_end->read_q == queue)
        reselect_read_queue( pipe_end, 0 );
}

static enum server_fd_type pipe_end_get_fd_type( struct fd *fd )
{
    return FD_TYPE_DEVICE;
}

static void pipe_end_peek( struct pipe_end *pipe_end )
{
    unsigned reply_size = get_reply_max_size();
    FILE_PIPE_PEEK_BUFFER *buffer;
    struct pipe_message *message;
    data_size_t avail = 0;
    data_size_t message_length = 0;

    if (reply_size < offsetof( FILE_PIPE_PEEK_BUFFER, Data ))
    {
        set_error( STATUS_INFO_LENGTH_MISMATCH );
        return;
    }
    reply_size -= offsetof( FILE_PIPE_PEEK_BUFFER, Data );

    switch (pipe_end->state)
    {
    case FILE_PIPE_CONNECTED_STATE:
        break;
    case FILE_PIPE_CLOSING_STATE:
        if (!list_empty( &pipe_end->message_queue )) break;
        set_error( STATUS_PIPE_BROKEN );
        return;
    default:
        set_error( pipe_end->pipe ? STATUS_INVALID_PIPE_STATE : STATUS_PIPE_DISCONNECTED );
        return;
    }

    LIST_FOR_EACH_ENTRY( message, &pipe_end->message_queue, struct pipe_message, entry )
        avail += message->iosb->in_size - message->read_pos;
    reply_size = min( reply_size, avail );

    if (avail && pipe_end->pipe->message_mode)
    {
        message = LIST_ENTRY( list_head(&pipe_end->message_queue), struct pipe_message, entry );
        message_length = message->iosb->in_size - message->read_pos;
        reply_size = min( reply_size, message_length );
    }

    if (!(buffer = set_reply_data_size( offsetof( FILE_PIPE_PEEK_BUFFER, Data[reply_size] )))) return;
    buffer->NamedPipeState    = pipe_end->state;
    buffer->ReadDataAvailable = avail;
    buffer->NumberOfMessages  = 0;  /* FIXME */
    buffer->MessageLength     = message_length;

    if (reply_size)
    {
        data_size_t write_pos = 0, writing;
        LIST_FOR_EACH_ENTRY( message, &pipe_end->message_queue, struct pipe_message, entry )
        {
            writing = min( reply_size - write_pos, message->iosb->in_size - message->read_pos );
            memcpy( buffer->Data + write_pos, (const char *)message->iosb->in_data + message->read_pos,
                    writing );
            write_pos += writing;
            if (write_pos == reply_size) break;
        }
    }
    if (message_length > reply_size) set_error( STATUS_BUFFER_OVERFLOW );
}

static void pipe_end_transceive( struct pipe_end *pipe_end, struct async *async )
{
    struct pipe_message *message;
    struct iosb *iosb;

    if (!pipe_end->connection)
    {
        set_error( pipe_end->pipe ? STATUS_INVALID_PIPE_STATE : STATUS_PIPE_DISCONNECTED );
        return;
    }

    if (!(pipe_end->flags & NAMED_PIPE_MESSAGE_STREAM_READ))
    {
        set_error( STATUS_INVALID_READ_MODE );
        return;
    }

    /* not allowed if we already have read data buffered */
    if (!list_empty( &pipe_end->message_queue ))
    {
        set_error( STATUS_PIPE_BUSY );
        return;
    }

    iosb = async_get_iosb( async );
    /* ignore output buffer copy transferred because of METHOD_NEITHER */
    iosb->in_size -= iosb->out_size;
    /* transaction never blocks on write, so just queue a message without async */
    message = queue_message( pipe_end->connection, iosb );
    release_object( iosb );
    if (!message) return;
    reselect_read_queue( pipe_end->connection, 0 );

    begin_binding_read( pipe_end );
    queue_async( &pipe_end->read_q, async );
    reselect_read_queue( pipe_end, 0 );
    set_error( STATUS_PENDING );
}

/* As on Windows (measured on Windows 11): FSCTL_PIPE_GET_CONNECTION_ATTRIBUTE answers the client's attributes,
 * FSCTL_PIPE_GET_PIPE_ATTRIBUTE the server's and FSCTL_PIPE_GET_HANDLE_ATTRIBUTE none (nothing sets handle
 * attributes); any other name fails with STATUS_NOT_FOUND, a name without its terminating null with
 * STATUS_INVALID_PARAMETER, a short output buffer with STATUS_BUFFER_TOO_SMALL */
static void pipe_end_get_connection_attribute( struct pipe_end *pipe_end, ioctl_code_t code )
{
    const char *attr = get_req_data();
    data_size_t value_size, attr_size = get_req_data_size();
    int conn = code == FSCTL_PIPE_GET_CONNECTION_ATTRIBUTE, pipe_attr = code == FSCTL_PIPE_GET_PIPE_ATTRIBUTE;
    process_id_t client_pid = pipe_end->client_pid;
    /* after DisconnectNamedPipe, as on Windows (kernel32:pipe): the client end answers nothing, the server end (also
     * a listening one) has no client but still its own id */
    int disconnected = pipe_end->state == FILE_PIPE_DISCONNECTED_STATE || pipe_end->state == FILE_PIPE_LISTENING_STATE;
    void *value;

    if (!attr_size || attr[attr_size - 1])
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }
    if (disconnected && pipe_end->obj.ops == &pipe_client_ops)
    {
        set_error( STATUS_PIPE_DISCONNECTED );
        return;
    }
    if (conn && attr_size == sizeof("ClientProcessId") && !memcmp( attr, "ClientProcessId", attr_size ))
    {
        if (disconnected && pipe_end->obj.ops == &pipe_server_ops)
        {
            set_error( STATUS_NOT_FOUND );
            return;
        }
        /* a bridged opener's id, once its block went to another server, may name another process: 0 then */
        if (pipe_end->client_lease && !session0_id_lease_current( client_pid, pipe_end->client_lease ))
            client_pid = 0;
        value = &client_pid;
        value_size = sizeof(client_pid);
    }
    else if (pipe_attr && attr_size == sizeof("ServerProcessId") && !memcmp( attr, "ServerProcessId", attr_size ))
    {
        value = &pipe_end->server_pid;
        value_size = sizeof(pipe_end->server_pid);
    }
    else if (conn && attr_size == sizeof("ClientSessionId") && !memcmp( attr, "ClientSessionId", attr_size ))
    {
        /* an unknown session fails: 0 would be session 0's, the answer a service trusts most */
        if (pipe_end->client_session == PIPE_SESSION_UNKNOWN)
        {
            set_error( STATUS_NOT_FOUND );
            return;
        }
        value = &pipe_end->client_session;
        value_size = sizeof(pipe_end->client_session);
    }
    else if (pipe_attr && attr_size == sizeof("ServerSessionId") && !memcmp( attr, "ServerSessionId", attr_size ))
    {
        /* the session of the process that created the server end, also after DisconnectNamedPipe on that end */
        if (pipe_end->server_session == PIPE_SESSION_UNKNOWN)
        {
            set_error( STATUS_NOT_FOUND );
            return;
        }
        value = &pipe_end->server_session;
        value_size = sizeof(pipe_end->server_session);
    }
    else
    {
        set_error( STATUS_NOT_FOUND );
        return;
    }

    if (get_reply_max_size() < value_size)
    {
        set_error( STATUS_BUFFER_TOO_SMALL );
        return;
    }

    set_reply_data( value, value_size );
}

static void pipe_end_ioctl( struct pipe_end *pipe_end, ioctl_code_t code, struct async *async )
{
    switch(code)
    {
    case FSCTL_PIPE_GET_CONNECTION_ATTRIBUTE:
    case FSCTL_PIPE_GET_PIPE_ATTRIBUTE:
    case FSCTL_PIPE_GET_HANDLE_ATTRIBUTE:
        pipe_end_get_connection_attribute( pipe_end, code );
        break;

    case FSCTL_PIPE_PEEK:
        pipe_end_peek( pipe_end );
        break;

    case FSCTL_PIPE_TRANSCEIVE:
        pipe_end_transceive( pipe_end, async );
        break;

    default:
        default_fd_ioctl( pipe_end->fd, code, async );
    }
}

static void pipe_server_get_client_token( struct pipe_server *server )
{
    struct pipe_end *client = server->pipe_end.connection;
    struct token *opener, *token;
    obj_handle_t handle;

    if (get_reply_max_size() < sizeof(handle))
    {
        set_error( STATUS_BUFFER_TOO_SMALL );
        return;
    }
    if (server->pipe_end.server_pid != get_process_id( current->process ))
    {
        set_error( STATUS_ACCESS_DENIED );
        return;
    }
    if (!client || client->obj.ops != &pipe_client_ops)
    {
        set_error( STATUS_CANNOT_IMPERSONATE );
        return;
    }
    opener = client->client_impersonated ? client->client_token : client->client_primary;
    if (!opener || !current->process->token ||
        token_impersonation_level( opener, current->process->token ) < SecurityIdentification)
    {
        set_error( STATUS_CANNOT_IMPERSONATE );
        return;
    }
    token = token_duplicate( opener, FALSE, SecurityIdentification, NULL, NULL, 0, NULL, 0, FALSE );
    if (!token) return;
    handle = alloc_handle( current->process, token, TOKEN_QUERY, 0 );
    release_object( token );
    if (handle) set_reply_data( &handle, sizeof(handle) );
}

static void pipe_server_ioctl( struct fd *fd, ioctl_code_t code, struct async *async )
{
    struct pipe_server *server = get_fd_user( fd );

    switch(code)
    {
    case FSCTL_WINE_PIPE_GET_CLIENT_TOKEN:
        pipe_server_get_client_token( server );
        return;

    case FSCTL_PIPE_LISTEN:
        switch(server->pipe_end.state)
        {
        case FILE_PIPE_LISTENING_STATE:
            break;
        case FILE_PIPE_DISCONNECTED_STATE:
            server->pipe_end.state = FILE_PIPE_LISTENING_STATE;
            list_add_tail( &server->pipe_end.pipe->listeners, &server->entry );
            break;
        case FILE_PIPE_CONNECTED_STATE:
            set_error( STATUS_PIPE_CONNECTED );
            return;
        case FILE_PIPE_CLOSING_STATE:
            set_error( STATUS_PIPE_CLOSING );
            return;
        }

        if (server->pipe_end.flags & NAMED_PIPE_NONBLOCKING_MODE)
        {
            set_error( STATUS_PIPE_LISTENING );
            return;
        }
        queue_async( &server->listen_q, async );
        async_wake_up( &server->pipe_end.pipe->waiters, STATUS_SUCCESS );
        set_error( STATUS_PENDING );
        return;

    case FSCTL_PIPE_DISCONNECT:
        switch(server->pipe_end.state)
        {
        case FILE_PIPE_CONNECTED_STATE:
            /* dump the client connection - all data is lost */
            assert( server->pipe_end.connection );
            release_object( server->pipe_end.connection->pipe );
            server->pipe_end.connection->pipe = NULL;
            break;
        case FILE_PIPE_CLOSING_STATE:
            break;
        case FILE_PIPE_LISTENING_STATE:
            set_error( STATUS_PIPE_LISTENING );
            return;
        case FILE_PIPE_DISCONNECTED_STATE:
            set_error( STATUS_PIPE_DISCONNECTED );
            return;
        }

        pipe_end_disconnect( &server->pipe_end, STATUS_PIPE_DISCONNECTED );
        /* B147: after a disconnect there is no client to impersonate */
        if (server->pipe_end.imp_token) release_object( server->pipe_end.imp_token );
        server->pipe_end.imp_token = NULL;
        server->pipe_end.client_sqos = 0;
        return;

    case FSCTL_PIPE_IMPERSONATE:
        /* impersonate the client's token, at the level the server may have for it and the client allowed (B147:
         * stock Wine impersonated the server's own token). The server end keeps the client's last token, so this
         * works after the client is gone, as on Windows. A client of another session (a bridge, T5.2) has its bound
         * token */
        {
            struct pipe_end *client = server->pipe_end.connection;
            struct token *token, *client_token;
            unsigned int sqos = client ? client->client_sqos : server->pipe_end.client_sqos;
            int level;

            if (client) client_token = client->imp_token ? client->imp_token : client->client_token;
            else client_token = server->pipe_end.imp_token;
            if (!client_token || !current->process->token)
            {
                set_error( STATUS_CANNOT_IMPERSONATE );
                return;
            }
            level = token_impersonation_level( client_token, current->process->token );
            if ((sqos & OPEN_SQOS_PRESENT) && (int)(sqos & OPEN_SQOS_LEVEL_MASK) < level)
                level = sqos & OPEN_SQOS_LEVEL_MASK;
            /* an anonymous client withholds its identity: Windows gives the server a token it cannot open
             * (ERROR_CANT_OPEN_ANONYMOUS, measured); there is no such token here, so no impersonation (deviation:
             * ImpersonateNamedPipeClient fails instead) */
            if (level < SecurityIdentification)
            {
                set_error( STATUS_CANNOT_IMPERSONATE );
                return;
            }
            /* B104: effective only (asked, or no quality of service, whose default it is on Windows): the server
             * sees none of the client's disabled privileges (measured on Windows 11) */
            if (!(sqos & OPEN_SQOS_PRESENT) || (sqos & OPEN_SQOS_EFFECTIVE))
                token = token_duplicate_effective( client_token, level );
            else token = token_duplicate( client_token, 0, level, NULL, NULL, 0, NULL, 0, FALSE );
            if (!token) return;
            if (current->token) release_object( current->token );
            current->token = token;
            return;
        }

    default:
        pipe_end_ioctl( &server->pipe_end, code, async );
    }
}

static void pipe_client_ioctl( struct fd *fd, ioctl_code_t code, struct async *async )
{
    struct pipe_end *client = get_fd_user( fd );

    switch(code)
    {
    case FSCTL_PIPE_LISTEN:
        set_error( STATUS_ILLEGAL_FUNCTION );
        return;

    default:
        pipe_end_ioctl( client, code, async );
    }
}

static void init_pipe_end( struct pipe_end *pipe_end, struct named_pipe *pipe,
                           unsigned int pipe_flags, data_size_t buffer_size )
{
    pipe_end->pipe = (struct named_pipe *)grab_object( pipe );
    pipe_end->fd = NULL;
    pipe_end->flags = pipe_flags;
    pipe_end->connection = NULL;
    pipe_end->client_token = NULL;
    pipe_end->client_process = NULL;
    pipe_end->client_held = NULL;
    pipe_end->client_primary = NULL;
    memset( &pipe_end->client_token_id, 0, sizeof(pipe_end->client_token_id) );
    memset( &pipe_end->client_modified_id, 0, sizeof(pipe_end->client_modified_id) );
    pipe_end->client_impersonated = 0;
    pipe_end->client_sqos = 0;
    pipe_end->imp_token = NULL;
    pipe_end->bridged_sd = NULL;
    pipe_end->client_session = PIPE_SESSION_UNKNOWN;
    pipe_end->client_lease = 0;
    /* also on the bridge's user side, which sets neither: FSCTL_PIPE_GET_CONNECTION_ATTRIBUTE reads them */
    pipe_end->client_pid = 0;
    pipe_end->server_pid = 0;
    pipe_end->server_session = PIPE_SESSION_UNKNOWN;
    memset( &pipe_end->consumed_writer, 0, sizeof(pipe_end->consumed_writer) );
    pipe_end->binding_reads = 0;
    pipe_end->consumed_valid = 0;
    pipe_end->acc_msg = NULL;
    pipe_end->acc_len = 0;
    pipe_end->acc_valid = 0;
#ifdef WEX_E1S6_TRANSPORT_TEST
    pipe_end->binding = NULL;
#endif
    pipe_end->buffer_size = buffer_size;
    init_async_queue( &pipe_end->read_q );
    init_async_queue( &pipe_end->write_q );
    list_init( &pipe_end->message_queue );
}

/* E1-S18e R8: is obj one end of a connected single-instance pipe whose server and client ends were
 * both created by the broker (CreatePipe)? Returns its peer (reference taken) and the pipe (no
 * reference). */
int named_pipe_anonymous_end( struct object *obj, struct process *broker, struct object **peer,
                              struct object **pipe )
{
    struct pipe_end *end, *other, *server, *client;

    if (obj->ops != &pipe_server_ops && obj->ops != &pipe_client_ops) return 0;
    end = (struct pipe_end *)obj;
    if (!(other = end->connection) || other->connection != end || !end->pipe || end->pipe != other->pipe) return 0;
    server = obj->ops == &pipe_server_ops ? end : other;
    client = server == end ? other : end;
    if (server->obj.ops != &pipe_server_ops || client->obj.ops != &pipe_client_ops) return 0;
    if (server->server_pid != get_process_id( broker ) || client->client_pid != get_process_id( broker )) return 0;
    if (end->pipe->maxinstances != 1 || end->pipe->instances != 1) return 0;
    *peer = grab_object( &other->obj );
    *pipe = &end->pipe->obj;
    return 1;
}

static struct pipe_server *create_pipe_server( struct named_pipe *pipe, unsigned int options,
                                               unsigned int pipe_flags )
{
    struct pipe_server *server;

    server = alloc_object( &pipe_server_ops );
    if (!server)
        return NULL;

    server->options = options;
    server->reserved = 0;
    init_pipe_end( &server->pipe_end, pipe, pipe_flags, pipe->insize );
    server->pipe_end.state = FILE_PIPE_LISTENING_STATE;
    server->pipe_end.server_pid = get_process_id( current->process );
    server->pipe_end.server_session = current->process->token ? token_get_session_id( current->process->token )
                                                              : PIPE_SESSION_UNKNOWN;
    init_async_queue( &server->listen_q );

    list_add_tail( &pipe->listeners, &server->entry );
    if (!(server->pipe_end.fd = alloc_pseudo_fd( &pipe_server_fd_ops, &server->pipe_end.obj, options )))
    {
        release_object( server );
        return NULL;
    }
    allow_fd_caching( server->pipe_end.fd );
    set_fd_signaled( server->pipe_end.fd, 1 );
    async_wake_up( &pipe->waiters, STATUS_SUCCESS );
    return server;
}

/* B147: the token a server impersonates for its client. A client that asked for static tracking (a quality of service
 * without dynamic tracking) is seen as it was at the open, a copy; otherwise, as on Windows, as it is when it opens and
 * at each write, its thread token or else its primary (a client that reverts is seen with its primary). The server end
 * keeps the latest, so that the server impersonates its client after the client is gone. The caller has refused a
 * thread token below impersonation level (the open, a dynamic write). This is imp_token only: client_token stays the
 * identity the client opened with. */
static void pipe_client_capture_token( struct pipe_end *client )
{
    struct token *token = current->token ? current->token : current->process->token;
    struct pipe_end *server = client->connection;

    if (!token) return;
    if ((client->client_sqos & OPEN_SQOS_PRESENT) && !(client->client_sqos & OPEN_SQOS_DYNAMIC))
    {
        if (client->imp_token) return;  /* static: the copy made at the open */
        if (!(token = token_snapshot( token ))) return;
    }
    else grab_object( token );
    if (client->imp_token) release_object( client->imp_token );
    client->imp_token = token;
    if (server)
    {
        if (server->imp_token) release_object( server->imp_token );
        server->imp_token = (struct token *)grab_object( token );
        server->client_sqos = client->client_sqos;
    }
}

static struct pipe_end *create_pipe_client( struct named_pipe *pipe, data_size_t buffer_size, unsigned int options )
{
    struct pipe_end *client;

    client = alloc_object( &pipe_client_ops );
    if (!client)
        return NULL;

    init_pipe_end( client, pipe, 0, buffer_size );
    client->state = FILE_PIPE_CONNECTED_STATE;
    client->client_pid = get_process_id( current->process );
    client->client_session = current->process->token ? token_get_session_id( current->process->token ) : PIPE_SESSION_UNKNOWN;
    client->client_process = (struct process *)grab_object( current->process );
    client->client_impersonated = (current->token != NULL);
    if (current->process->token)
    {
        client->client_primary = (struct token *)grab_object( current->process->token );
        token_get_ids( client->client_primary, &client->client_token_id, &client->client_modified_id );
    }
    /* the opener's identity (B147): its thread token if it impersonates, else its primary; and the token the server
     * impersonates, as the opener's quality of service asks */
    {
        struct token *token = current->token ? current->token : current->process->token;
        if (token) client->client_token = (struct token *)grab_object( token );
    }
    client->client_sqos = open_file_sqos;
    pipe_client_capture_token( client );

    client->fd = alloc_pseudo_fd( &pipe_client_fd_ops, &client->obj, options );
    if (!client->fd)
    {
        release_object( client );
        return NULL;
    }
    allow_fd_caching( client->fd );
    set_fd_signaled( client->fd, 1 );

    return client;
}

static int named_pipe_link_name( struct object *obj, struct object_name *name, struct object *parent )
{
    if (parent->ops == &named_pipe_dir_ops) parent = &((struct named_pipe_device_file *)parent)->device->obj;
    if (parent->ops != &named_pipe_device_ops)
    {
        set_error( STATUS_OBJECT_NAME_INVALID );
        return 0;
    }
    namespace_add( ((struct named_pipe_device *)parent)->pipes, name );
    name->parent = grab_object( parent );
    return 1;
}

/* B179: a client open as Windows checks it against the pipe's descriptor (measured, WineExplorer's
 * docs/B164_BRIDGED_PIPE_ACCESS.md): the request mapped with the pipe type's file mapping, without
 * FILE_CREATE_PIPE_INSTANCE (FILE_APPEND_DATA, which GENERIC_WRITE brings: never checked on a client open, yet granted;
 * a client end cannot make instances), and always with SYNCHRONIZE | FILE_READ_ATTRIBUTES, which every client grant
 * carries; MAXIMUM_ALLOWED gives what the descriptor grants. The one place of the rule: pipe_client_request shapes a
 * request on obj (a pipe or a client end) into the access to check, and gives the instance bit to add back once
 * granted; pipe_client_check (the open) and check_object_access (a client end's handle, B159) both use it */
unsigned int pipe_client_request( struct object *obj, unsigned int access, unsigned int *instance )
{
    unsigned int mapped = map_obj_access( obj, access );

    *instance = (mapped & MAXIMUM_ALLOWED) ? 0 : mapped & FILE_CREATE_PIPE_INSTANCE;
    return (mapped & ~FILE_CREATE_PIPE_INSTANCE) | SYNCHRONIZE | FILE_READ_ATTRIBUTES;
}

/* a client open: *granted, the client's grant; token NULL: the caller's */
static int pipe_client_check( struct token *token, struct named_pipe *pipe, unsigned int access,
                              unsigned int *granted )
{
    const unsigned int base = SYNCHRONIZE | FILE_READ_ATTRIBUTES;
    unsigned int instance, check = pipe_client_request( &pipe->obj, access, &instance );

    if (!check_object_access( token, &pipe->obj, &check )) return 0;
    if ((check & base) != base)  /* MAXIMUM_ALLOWED without the base rights */
    {
        set_error( STATUS_ACCESS_DENIED );
        return 0;
    }
    *granted = check | instance;
    return 1;
}

static struct object *named_pipe_open_file( struct object *obj, unsigned int access,
                                            unsigned int sharing, unsigned int options )
{
    struct named_pipe *pipe = (struct named_pipe *)obj;
    struct pipe_server *server;
    struct pipe_end *client;
    unsigned int pipe_sharing, checked;

    if (pipe->s0_name)  /* checked in session 0 (bridge accept) */
    {
        /* B147: no open with a thread token below impersonation level, a session 0 pipe's included (below) */
        if (token_below_impersonation( current->token ))
        {
            set_error( STATUS_BAD_IMPERSONATION_LEVEL );
            return NULL;
        }
        /* B284: in session 0, an endpoint of a linked session's server (its X call, then the open again) */
        if (pipe->s0_reverse) return x_pipe_open( &pipe->obj, pipe->s0_name, pipe->s0_len, access, options );
        return pipe_bridge_open_remote( pipe, access, options );
    }
    /* the pipe's descriptor decides who may open it (B159, by Windows' client rules since B179): the client end has
     * no descriptor of its own, so the handle's check (alloc_handle) does not see it */
    if (!pipe_client_check( NULL, pipe, access, &checked )) return NULL;
    /* B147: an opener impersonating below impersonation level has no context to give the server (Windows refuses
     * any open with it; check_object_access does so only while elevation is enforced) */
    if (token_below_impersonation( current->token ))
    {
        set_error( STATUS_BAD_IMPERSONATION_LEVEL );
        return NULL;
    }
    if (list_empty( &pipe->listeners ))
    {
        set_error( STATUS_PIPE_NOT_AVAILABLE );
        return NULL;
    }
    server = LIST_ENTRY( list_head( &pipe->listeners ), struct pipe_server, entry );

    pipe_sharing = pipe->sharing;
    if (((access & GENERIC_READ) && !(pipe_sharing & FILE_SHARE_READ)) ||
        ((access & GENERIC_WRITE) && !(pipe_sharing & FILE_SHARE_WRITE)))
    {
        set_error( STATUS_ACCESS_DENIED );
        return NULL;
    }

    if ((client = create_pipe_client( pipe, pipe->outsize, options )))
    {
        async_wake_up( &server->listen_q, STATUS_SUCCESS );
        server->pipe_end.state = FILE_PIPE_CONNECTED_STATE;
        server->pipe_end.connection = client;
        client->connection = &server->pipe_end;
        /* B147: the server end keeps its client's token, also after the client is gone */
        if (server->pipe_end.imp_token) release_object( server->pipe_end.imp_token );
        server->pipe_end.imp_token = client->imp_token ? (struct token *)grab_object( client->imp_token ) : NULL;
        server->pipe_end.client_sqos = client->client_sqos;
        server->pipe_end.client_pid = client->client_pid;
        if (server->pipe_end.client_held) release_object( server->pipe_end.client_held );
        server->pipe_end.client_held = client->client_process ? (struct process *)grab_object( client->client_process )
                                                              : NULL;
        server->pipe_end.client_lease = 0;  /* a local client (the instance may have served a bridge before) */
        server->pipe_end.client_session = client->client_session;
        client->server_pid = server->pipe_end.server_pid;
        client->server_session = server->pipe_end.server_session;
        list_remove( &server->entry );
    }
    return client ? &client->obj : NULL;
}

static void named_pipe_device_ioctl( struct fd *fd, ioctl_code_t code, struct async *async )
{
    switch(code)
    {
    case FSCTL_PIPE_WAIT:
    case FSCTL_PIPE_LISTEN:
    case FSCTL_PIPE_IMPERSONATE:
        set_error( STATUS_ILLEGAL_FUNCTION );
        return;

    case FSCTL_PIPE_DISCONNECT:
    case FSCTL_PIPE_TRANSCEIVE:
        set_error( STATUS_PIPE_DISCONNECTED );
        return;

    case FSCTL_PIPE_QUERY_CLIENT_PROCESS:
        set_error( STATUS_INVALID_PARAMETER );
        return;

    default:
        default_fd_ioctl( fd, code, async );
    }
}

static void named_pipe_dir_ioctl( struct fd *fd, ioctl_code_t code, struct async *async )
{
    struct named_pipe_device *device = get_fd_user( fd );

    switch(code)
    {
    case FSCTL_PIPE_WAIT:
        {
            const FILE_PIPE_WAIT_FOR_BUFFER *buffer = get_req_data();
            data_size_t size = get_req_data_size();
            struct named_pipe *pipe;
            timeout_t when;
            struct object_params params = { .ops = &named_pipe_ops, .root = &device->obj };

            if (size < sizeof(*buffer) ||
                size < FIELD_OFFSET(FILE_PIPE_WAIT_FOR_BUFFER, Name[buffer->NameLength/sizeof(WCHAR)]))
            {
                set_error( STATUS_INVALID_PARAMETER );
                return;
            }
            params.name.str = buffer->Name;
            params.name.len = (buffer->NameLength / sizeof(WCHAR)) * sizeof(WCHAR);
            if (!(pipe = open_named_object( &params ))) return;
            if (pipe->s0_name && pipe->s0_reverse)
            {
                /* B284 (R5): an endpoint of a linked session's server; the async waits for its X call */
                x_pipe_wait( pipe->s0_name, pipe->s0_len, async,
                             buffer->TimeoutSpecified ? buffer->Timeout.QuadPart : pipe->timeout );
                release_object( pipe );
                return;
            }
            if (pipe->s0_name)
            {
                /* T5.2: a pipe of session 0. A missing one is not found, as on Windows, else an RPC client's
                 * connect loop (open fails, wait succeeds) spins for ever; whether an instance is free shows at
                 * the open */
                struct token *token = current->token ? current->token : current->process->token;
                unsigned int status = session0_wait_pipe( token, pipe->s0_name, pipe->s0_len );

                if (status) set_error( status );
                release_object( pipe );
                return;
            }

            if (list_empty( &pipe->listeners ))
            {
                queue_async( &pipe->waiters, async );
                when = buffer->TimeoutSpecified ? buffer->Timeout.QuadPart : pipe->timeout;
                async_set_timeout( async, when, STATUS_IO_TIMEOUT );
                set_error( STATUS_PENDING );
            }

            release_object( pipe );
            return;
        }

    default:
        named_pipe_device_ioctl( fd, code, async );
    }
}


/* WineExplorer H1: names that only LocalSystem may serve in session 0 (the accounts service's: plain and as the
 * bridged name a session 0 process would use); 1 when the pipe has one */
static const struct sid accounts_service_sid =
    { SID_REVISION, SECURITY_SERVICE_ID_RID_COUNT, SECURITY_NT_AUTHORITY,
      { SECURITY_SERVICE_ID_BASE_RID, WEX_ACCOUNTS_SERVICE_RIDS } };

static int pipe_name_reserved( struct named_pipe *pipe )
{
    static const WCHAR accounts[] = {'a','c','c','o','u','n','t','s'};
    static const WCHAR bridged[] = {'W','e','x','S','e','s','s','i','o','n','0','\\','a','c','c','o','u','n','t','s'};
    data_size_t len;
    const WCHAR *name;

    if (!session0_server || !(name = get_object_name( &pipe->obj, &len ))) return 0;
    return (len == sizeof(accounts) && !memicmp_strW( name, accounts, len )) ||
           (len == sizeof(bridged) && !memicmp_strW( name, bridged, len ));
}

DECL_HANDLER(create_named_pipe)
{
    struct named_pipe *pipe;
    struct pipe_server *server;
    unsigned int instance_access = 0;
    int reserved;
    struct named_pipe_init_data data = { .maxinstances = req->maxinstances, .outsize = req->outsize,
                                         .insize = req->insize, .sharing = req->sharing,
                                         .timeout = req->timeout, .flags = req->flags };
    struct object_params params = { .ops = &named_pipe_ops, .init_data = &data };

    if (!get_req_object_attributes( &params )) return;

    if (!req->sharing || (req->sharing & ~(FILE_SHARE_READ | FILE_SHARE_WRITE)) ||
        (!(req->flags & NAMED_PIPE_MESSAGE_STREAM_WRITE) && (req->flags & NAMED_PIPE_MESSAGE_STREAM_READ)))
    {
        if (params.root) release_object( params.root );
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }

    if (!req->access)
    {
        if (params.root) release_object( params.root );
        set_error( STATUS_ACCESS_DENIED );
        return;
    }

    if (!params.name.len)  /* pipes need a root directory even without a name */
    {
        if (!params.objattr->rootdir)
        {
            set_error( STATUS_OBJECT_PATH_SYNTAX_BAD );
            return;
        }
        if (!(params.root = get_handle_obj( current->process, params.objattr->rootdir, 0, NULL ))) return;
    }

    creating_pipe = 1;  /* B17: an lrpc\ name is this server's own when created here */
    switch (req->disposition)
    {
    case FILE_OPEN:
        pipe = open_named_object( &params );
        break;
    case FILE_CREATE:
    case FILE_OPEN_IF:
        params.attr |= OBJ_OPENIF;
        pipe = create_named_object( &params );
        reply->created = (pipe && get_error() != STATUS_OBJECT_NAME_EXISTS);
        if (reply->created) pipe->creator = (struct process *)grab_object( current->process );
        break;
    default:
        pipe = NULL;
        set_error( STATUS_INVALID_PARAMETER );
        break;
    }
    creating_pipe = 0;

    if (params.root) release_object( params.root );
    if (!pipe) return;
    if (pipe->s0_name)  /* T5.2: session 0's pipes are served in session 0 only */
    {
        release_object( pipe );
        set_error( STATUS_ACCESS_DENIED );
        return;
    }
    /* H1: in session 0 only LocalSystem (its primary token, not impersonating) makes instances of a reserved name;
     * they are marked, and accounts_forward serves only marked instances */
    /* the accounts service only (B114): LocalSystem, not impersonating, with NT SERVICE\wexaccounts */
    if ((reserved = pipe_name_reserved( pipe )) &&
        (current->token || !current->process->token ||
         token_service_account( current->process->token ) != SERVICE_ACCOUNT_SYSTEM ||
         !token_sid_present( current->process->token, &accounts_service_sid, FALSE )))
    {
        release_object( pipe );
        set_error( STATUS_ACCESS_DENIED );
        return;
    }
    /* B165: a pipe made without a descriptor gets Windows' default, from the effective token (an impersonating
     * creator's client is the creator), once, with its first instance; an explicit descriptor is kept as given */
    if (reply->created && !pipe->obj.sd)
    {
        struct token *token = current->token ? current->token : current->process->token;

        if (token && !(pipe->obj.sd = make_pipe_default_sd( token )))
        {
            release_object( pipe );
            return;
        }
    }
    /* B284 (R1): a service's ncalrpc name made in session 0 stays session 0's (the remembered set); is_lrpc_pipe_name
     * leaves out the dynamic LRPC<pid>.<n> names (C1) */
    if (reply->created && session0_server)
    {
        data_size_t name_len;
        const WCHAR *name = get_object_name( &pipe->obj, &name_len );

        if (name && is_lrpc_pipe_name( name, name_len )) x_pipe_remember( name, name_len, current->process );
    }

    if (!reply->created)
    {
        /* B162: a further instance needs FILE_CREATE_PIPE_INSTANCE on the pipe, as on Windows, checked before an
         * instance is counted (otherwise a client allowed to write could serve the pipe's clients itself), and its
         * handle gets what the pipe's descriptor grants of the access asked for: the server end has no descriptor of
         * its own, and its handle could otherwise rewrite the pipe's (WRITE_DAC). The process that made the first
         * instance adds instances as it made that one: rpcrt4 makes one per ncalrpc connection, for an endpoint
         * whose descriptor (a port's on Windows, where no such right exists) need not grant its own server */
        if (pipe->creator != current->process &&
            (instance_access = map_obj_access( &pipe->obj, req->access ) | FILE_CREATE_PIPE_INSTANCE) &&
            !check_object_access( NULL, &pipe->obj, &instance_access ))
        {
            release_object( pipe );
            return;
        }
        if (pipe->maxinstances <= pipe->instances)
        {
            set_error( STATUS_INSTANCE_NOT_AVAILABLE );
            release_object( pipe );
            return;
        }
        if (pipe->sharing != req->sharing || req->disposition == FILE_CREATE)
        {
            set_error( STATUS_ACCESS_DENIED );
            release_object( pipe );
            return;
        }
        clear_error(); /* clear the name collision */
    }

    server = create_pipe_server( pipe, req->options, req->flags );
    if (server)
    {
        server->reserved = reserved;
        reply->handle = !instance_access ? alloc_handle( current->process, server, req->access, params.attr )
                                         : alloc_handle_no_access_check( current->process, server, instance_access, params.attr );
        pipe->instances++;
        release_object( server );
    }

    release_object( pipe );
}

/* WineExplorer private: opener and the single complete request message consumed by this server end. */
static int check_pipe_writer_binding( struct pipe_end *client, struct pipe_writer *writer )
{
    struct luid opener_id, opener_modified, writer_id, writer_modified;
    token_get_ids( client->client_primary, &opener_id, &opener_modified );
    token_get_ids( writer->primary, &writer_id, &writer_modified );
#define CHECK_WRITER(c, site) do { if (!(c)) { E1S6_BINDING_AUDIT( site ); \
    set_error( STATUS_ACCESS_DENIED ); return 0; } } while (0)
    CHECK_WRITER( !client->client_impersonated, "opener-impersonated" );
    CHECK_WRITER( !writer->impersonated, "writer-impersonated" );
    CHECK_WRITER( writer->process == client->client_process, "writer-process" );
    CHECK_WRITER( writer->primary == client->client_primary, "writer-primary" );
    CHECK_WRITER( client->client_process->token == client->client_primary, "opener-primary-current" );
    CHECK_WRITER( !memcmp( &opener_id, &client->client_token_id, sizeof(opener_id) ), "opener-token-id" );
    CHECK_WRITER( !memcmp( &opener_modified, &client->client_modified_id, sizeof(opener_modified) ), "opener-modified-id" );
    CHECK_WRITER( !memcmp( &writer_id, &writer->token_id, sizeof(writer_id) ), "writer-token-id" );
    CHECK_WRITER( !memcmp( &writer_modified, &writer->modified_id, sizeof(writer_modified) ), "writer-modified-id" );
#undef CHECK_WRITER
    return 1;
}

DECL_HANDLER(get_pipe_caller_binding)
{
    struct pipe_end *server, *client;
    struct pipe_writer *writer;
    struct luid token_id, modified_id;
    obj_handle_t process = 0, token = 0, writer_process = 0, writer_token = 0;

#ifdef WEX_E1S6_TRANSPORT_TEST
    if (session0_server)  /* E1 R9: session 0's broker B0 endorses its S6 channel (wex_e1lab_pipe.c) */
    {
        e1lab_pipe_session0_endorse( get_req_data(), get_req_data_size() );
        return;
    }
#endif
    /* Keep the same system-role / SeTcbPrivilege gate as create_linked_token. */
    if (!elevation_enforced() || !sysrun_process_is_tcb_system( current->process ))
    {
        E1S6_BINDING_AUDIT( "authority" );
        set_error( STATUS_ACCESS_DENIED );
        return;
    }

    server = (struct pipe_end *)get_handle_obj( current->process, req->pipe,
                                               FILE_READ_ATTRIBUTES, &pipe_server_ops );
    if (!server)
    {
        E1S6_BINDING_AUDIT( "server-handle" );
        if (get_error() == STATUS_INVALID_HANDLE || get_error() == STATUS_OBJECT_TYPE_MISMATCH)
            set_error( STATUS_INVALID_PARAMETER_1 );
        return;
    }

    if (server->state != FILE_PIPE_CONNECTED_STATE || !(client = server->connection))
    {
        E1S6_BINDING_AUDIT( "connection" );
        set_error( STATUS_PIPE_DISCONNECTED );
        goto done;
    }
    writer = &server->consumed_writer;
    if (!client->client_process || !client->client_primary || !server->consumed_valid ||
        !writer->process || !writer->primary)
    {
        E1S6_BINDING_AUDIT( "consumed-provenance" );
        set_error( STATUS_ACCESS_DENIED );
        goto done;
    }

    if (get_req_data_size())
    {
        if (!check_pipe_writer_binding( client, writer )) goto done;

#ifdef WEX_E1S6_TRANSPORT_TEST
        if (get_req_data_size() >= 4 && !memcmp( get_req_data(), "E1R8", 4 ))
        {
            /* the lab's R8 operations on this server end's binding (wex_e1lab_pipe.c) */
            if (!e1lab_pipe_e1r8_op( &server->binding, client->client_process, client->client_primary,
                                     writer->process, writer->desktop, get_req_data(), get_req_data_size() ))
                goto done;
        }
        else
#endif
        if (!sysrun_e1s6_endorse( get_req_data(), get_req_data_size() )) goto done;
    }

    process = alloc_handle( current->process, client->client_process,
                            SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_QUERY_INFORMATION, 0 );
    if (!process) { E1S6_BINDING_AUDIT( "allocate-opener-process" ); goto done; }
    token = alloc_handle( current->process, client->client_primary, TOKEN_QUERY, 0 );
    if (!token) { E1S6_BINDING_AUDIT( "allocate-opener-token" ); goto done; }
    writer_process = alloc_handle( current->process, writer->process,
                                   SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_QUERY_INFORMATION, 0 );
    if (!writer_process) { E1S6_BINDING_AUDIT( "allocate-writer-process" ); goto done; }
    writer_token = alloc_handle( current->process, writer->primary, TOKEN_QUERY, 0 );
    if (!writer_token) { E1S6_BINDING_AUDIT( "allocate-writer-token" ); goto done; }

    token_get_ids( client->client_primary, &token_id, &modified_id );
    reply->process = process;
    reply->token = token;
    reply->pid = client->client_pid;
    reply->start_time = client->client_process->start_time;
    reply->token_id = client->client_token_id;
    reply->modified_id = client->client_modified_id;
    reply->impersonated = client->client_impersonated;
    reply->token_current = client->client_primary == client->client_process->token &&
                           token_id.low_part == client->client_token_id.low_part &&
                           token_id.high_part == client->client_token_id.high_part &&
                           modified_id.low_part == client->client_modified_id.low_part &&
                           modified_id.high_part == client->client_modified_id.high_part;
    reply->writer_process = writer_process;
    reply->writer_token = writer_token;
    reply->writer_token_id = writer->token_id;
    reply->writer_modified_id = writer->modified_id;
    reply->version = PIPE_CALLER_BINDING_VERSION;
    reply->writer_flags = PIPE_WRITER_VALID;
    if (writer->impersonated) reply->writer_flags |= PIPE_WRITER_IMPERSONATED;
    token_get_ids( writer->primary, &token_id, &modified_id );
    if (writer->primary == writer->process->token &&
        token_id.low_part == writer->token_id.low_part && token_id.high_part == writer->token_id.high_part &&
        modified_id.low_part == writer->modified_id.low_part && modified_id.high_part == writer->modified_id.high_part)
        reply->writer_flags |= PIPE_WRITER_TOKEN_CURRENT;

done:
    if (get_error())
    {
        if (writer_token) close_handle( current->process, writer_token );
        if (writer_process) close_handle( current->process, writer_process );
        if (token) close_handle( current->process, token );
        if (process) close_handle( current->process, process );
    }
    release_object( server );
}

/* WineExplorer system tier T5.2: pipes of session 0.
 *
 * A program of a session that opens \Device\NamedPipe\WexSession0\<name> gets a client end whose other end is a
 * bridge: its server asks session 0 (session0_open_pipe), with the opener's token, for <name>; session 0 connects
 * a bridge of its own as the client of one of that pipe's listening instances, with the described token as the
 * client's token, so that the service impersonates the real caller. The two bridges are joined by a stream
 * socket; each message is sent as a 4-byte length (little endian) and its data, so message boundaries survive.
 * Only the pipes that session 0 lists may be opened this way.
 *
 * Flush acknowledgements and flow control (BXSRV-23):
 *   Wire format on the stream socket (little endian):
 *     0 .. PIPE_BRIDGE_MAX_MESSAGE   data frame: 4-byte length, followed by that many bytes.
 *     PIPE_BRIDGE_DISCONNECT (0xffffffff)  4 bytes only; server end disconnected (never accepted from a session
 *                                          client; sent only between frames).
 *     PIPE_BRIDGE_ACK (0xfffffffe)   20 bytes: 4-byte tag, 8-byte message count, 8-byte byte count.
 *   All other 4-byte headers end the connection.
 *
 *   A receiver increments its pending acknowledgement counters only when message_queue_read finishes and frees a
 *   delivered message (whole message read in message mode, all bytes of that queued frame read in byte mode,
 *   including zero-length messages; never on partial reads, arrival, or disconnect drops). Pending ACKs are sent
 *   between frames and ahead of new messages, using tx_ack/tx_ack_pos on partial sends so a full socket never
 *   loses or tears an ACK.
 *
 *   A sender's flush stays pending while its bridge's message_queue is non-empty OR tx_unacked_msgs is non-zero,
 *   using the same ASYNC_TYPE_WAIT queue as a local pipe. It wakes with STATUS_SUCCESS when both reach zero, or
 *   with pipe_end_disconnect's status (STATUS_PIPE_BROKEN / STATUS_PIPE_DISCONNECTED) if the connection ends.
 *
 *   To prevent head-of-line deadlock between ACKs and PIPE_BRIDGE_MAX_QUEUED on a single stream socket, each
 *   sender limits unacknowledged data to PIPE_BRIDGE_MAX_QUEUED bytes (or one frame up to PIPE_BRIDGE_MAX_MESSAGE
 *   when tx_in_flight_bytes is zero) and PIPE_BRIDGE_MAX_UNACKED_MSGS messages, and each receiver keeps POLLIN
 *   enabled (and discards incoming frames within the window when draining after a close). An honest sender never
 *   fills the receiver's socket buffer past what the receiver drains immediately, so ACKs, disconnects, and EOF
 *   always arrive; a peer that sends past the window or sends an invalid ACK (zero count, count > unacked,
 *   bytes > in-flight, or clearing all messages with bytes left) has its connection closed immediately with no
 *   allocation, no wrap-around, and no effect on other connections. */

#define PIPE_BRIDGE_MAX_MESSAGE      (16 * 1024 * 1024)  /* a longer message ends the connection */
#define PIPE_BRIDGE_DISCONNECT       0xffffffff          /* a length that is no message: server end disconnected
                                                          * (DisconnectNamedPipe) */
#define PIPE_BRIDGE_ACK              0xfffffffe          /* a length that is no message: read acknowledgement
                                                          * (uint64_t msgs, uint64_t bytes, little endian) */
#define PIPE_BRIDGE_MAX_QUEUED       (4 * 1024 * 1024)   /* unacknowledged bytes allowed in flight (or 1 message) */
#define PIPE_BRIDGE_MAX_UNACKED_MSGS 16384               /* unacknowledged messages allowed in flight */
#define PIPE_BRIDGE_MAX_PER_USER     256                 /* session 0: open bridges per account */
#define PIPE_BRIDGE_DRAIN_IDLE_SECS  10                  /* idle drain limit between ACKs */
#define PIPE_BRIDGE_DRAIN_MAX_SECS   60                  /* total drain cap */

struct pipe_bridge
{
    struct pipe_end pipe_end;
    struct list     entry;         /* in bridges */
    int             alive;         /* holds its own reference until the connection ends */
    int             draining;      /* its peer closed: what it wrote is still being sent */
    int             broken;        /* protocol violation or OOM: finish immediately without draining */
    struct timeout_user *drain_timeout;
    timeout_t       drain_deadline;/* monotonic upper limit (60 s) for drain timeout resets */
    uid_t           peer_uid;      /* session 0 (or B284 session server): the peer's account; (uid_t)-1 on client */
    unsigned char   tx_head[4];    /* the length of the message being sent */
    unsigned int    tx_head_pos;
    unsigned char   tx_ack[20];    /* the acknowledgement frame being sent */
    unsigned int    tx_ack_pos;
    unsigned char   rx_head[4];    /* the length of the message being received */
    unsigned int    rx_head_pos;
    unsigned char   rx_ack[16];    /* the counts of the acknowledgement being received */
    int             rx_is_ack;     /* rx_pos/rx_size refer to rx_ack, not rx_data */
    unsigned char  *rx_data;
    data_size_t     rx_size;
    data_size_t     rx_pos;
    uint64_t        tx_unacked_msgs;    /* sent messages not yet acknowledged as read */
    uint64_t        tx_in_flight_bytes; /* bytes of those sent messages */
    uint64_t        rx_unacked_msgs;    /* delivered (or discarded while draining) messages not yet acked */
    uint64_t        rx_unacked_bytes;   /* bytes of those messages */
    uint64_t        ack_msgs_pending;   /* locally read messages waiting for an ACK frame */
    uint64_t        ack_bytes_pending;  /* bytes of those messages */
};

static struct list bridges = LIST_INIT( bridges );

static void put_le32( unsigned char *buf, data_size_t val )
{
    buf[0] = val;
    buf[1] = val >> 8;
    buf[2] = val >> 16;
    buf[3] = val >> 24;
}

static void put_le64( unsigned char *buf, uint64_t val )
{
    put_le32( buf, (data_size_t)val );
    put_le32( buf + 4, (data_size_t)(val >> 32) );
}

static data_size_t get_le32( const unsigned char *buf )
{
    return (data_size_t)buf[0] | ((data_size_t)buf[1] << 8) | ((data_size_t)buf[2] << 16) |
           ((data_size_t)buf[3] << 24);
}

static uint64_t get_le64( const unsigned char *buf )
{
    return (uint64_t)get_le32( buf ) | ((uint64_t)get_le32( buf + 4 ) << 32);
}

static int pipe_bridge_has_unacked( struct pipe_end *end )
{
    return end->obj.ops == &pipe_bridge_ops && ((struct pipe_bridge *)end)->tx_unacked_msgs != 0;
}

/* whether a part of the message is already on the socket (only the first one's can be) */
static int pipe_bridge_frame_started( struct pipe_end *end, const struct pipe_message *message )
{
    return end->obj.ops == &pipe_bridge_ops && ((struct pipe_bridge *)end)->tx_head_pos &&
           list_head( &end->message_queue ) == &message->entry;
}

static int pipe_bridge_can_send( const struct pipe_bridge *bridge, data_size_t size )
{
    if (bridge->tx_unacked_msgs >= PIPE_BRIDGE_MAX_UNACKED_MSGS) return 0;
    if (!bridge->tx_in_flight_bytes) return 1;
    return size <= PIPE_BRIDGE_MAX_QUEUED && bridge->tx_in_flight_bytes <= PIPE_BRIDGE_MAX_QUEUED - size;
}

/* called from message_queue_read when the local program has finished reading a whole queued message */
static void pipe_bridge_note_read( struct pipe_end *peer, data_size_t size )
{
    struct pipe_bridge *bridge;

    if (!peer->connection || peer->connection->obj.ops != &pipe_bridge_ops) return;
    bridge = (struct pipe_bridge *)peer->connection;
    if (!bridge->rx_unacked_msgs || bridge->rx_unacked_bytes < size)
    {
        if (!bridge->broken)
            fprintf( stderr, "pipe_bridge: read accounting mismatch (unacked %llu msgs, %llu bytes, read %u)\n",
                     (unsigned long long)bridge->rx_unacked_msgs, (unsigned long long)bridge->rx_unacked_bytes, size );
        bridge->broken = 1;
        if (bridge->pipe_end.fd) shutdown( get_unix_fd( bridge->pipe_end.fd ), SHUT_RDWR );
        return;
    }
    bridge->rx_unacked_msgs--;
    bridge->rx_unacked_bytes -= size;
    bridge->ack_msgs_pending++;
    bridge->ack_bytes_pending += size;
}

static int pipe_bridge_send_part( int sock, const unsigned char *buf, size_t len, unsigned int *pos )
{
    ssize_t ret;

    while (*pos < len)
    {
        ret = send( sock, buf + *pos, len - *pos, MSG_NOSIGNAL | MSG_DONTWAIT );
        if (ret <= 0) return 0;
        *pos += ret;
    }
    return 1;
}

/* called only at a frame boundary (!tx_head_pos && !tx_ack_pos) when ack_msgs_pending is non-zero */
static int pipe_bridge_send_ack( struct pipe_bridge *bridge, int sock )
{
    unsigned char buf[sizeof(bridge->tx_ack)];
    ssize_t ret;

    put_le32( buf, PIPE_BRIDGE_ACK );
    put_le64( buf + 4, bridge->ack_msgs_pending );
    put_le64( buf + 12, bridge->ack_bytes_pending );
    ret = send( sock, buf, sizeof(buf), MSG_NOSIGNAL | MSG_DONTWAIT );
    if (ret <= 0) return 0;  /* keep pending counts intact so POLLOUT retries without losing them */
    bridge->ack_msgs_pending = 0;
    bridge->ack_bytes_pending = 0;
    if ((size_t)ret == sizeof(buf)) return 1;
    memcpy( bridge->tx_ack, buf, sizeof(buf) );
    bridge->tx_ack_pos = ret;
    if (!pipe_bridge_send_part( sock, bridge->tx_ack, sizeof(bridge->tx_ack), &bridge->tx_ack_pos )) return 0;
    bridge->tx_ack_pos = 0;
    return 1;
}

static void pipe_bridge_dump( struct object *obj, int verbose )
{
    struct pipe_bridge *bridge = (struct pipe_bridge *)obj;
    fprintf( stderr, "Named pipe bridge connection=%p\n", bridge->pipe_end.connection );
}

static void pipe_bridge_destroy( struct object *obj )
{
    struct pipe_bridge *bridge = (struct pipe_bridge *)obj;

    list_remove( &bridge->entry );
    free( bridge->rx_data );
    pipe_end_destroy( obj );
}

static const struct object_ops pipe_bridge_ops =
{
    .size    = sizeof(struct pipe_bridge),
    .type    = &no_type,
    .dump    = pipe_bridge_dump,
    .destroy = pipe_bridge_destroy,
};

static void pipe_bridge_poll_event( struct fd *fd, int event );

static const struct fd_ops pipe_bridge_fd_ops =
{
    .poll_event = pipe_bridge_poll_event,
};

/* stop polling and drop the bridge's own reference (the last thing its caller does) */
static void pipe_bridge_finish( struct pipe_bridge *bridge )
{
    if (bridge->drain_timeout) remove_timeout_user( bridge->drain_timeout );
    bridge->drain_timeout = NULL;
    bridge->alive = 0;
    if (bridge->pipe_end.fd) set_fd_events( bridge->pipe_end.fd, -1 );
    release_object( bridge );
}

static void pipe_bridge_drain_timeout( void *private )
{
    struct pipe_bridge *bridge = private;

    bridge->drain_timeout = NULL;
    pipe_bridge_finish( bridge );
}

/* restart the 10 s idle drain timer when an ACK arrives, capped at drain_deadline (60 s total) */
static void pipe_bridge_reset_drain_timeout( struct pipe_bridge *bridge )
{
    timeout_t left;

    if (!bridge->draining || !bridge->drain_timeout) return;
    left = bridge->drain_deadline - monotonic_time;
    if (left <= 0) return;  /* existing timeout fires at once */
    if (left > (timeout_t)PIPE_BRIDGE_DRAIN_IDLE_SECS * TICKS_PER_SEC)
        left = (timeout_t)PIPE_BRIDGE_DRAIN_IDLE_SECS * TICKS_PER_SEC;
    remove_timeout_user( bridge->drain_timeout );
    bridge->drain_timeout = add_timeout_user( -left, pipe_bridge_drain_timeout, bridge );
}

/* the connection ended. What the peer wrote before it closed, and was told was written, is sent before the socket
 * closes (T5 review); a socket that takes nothing for 10 s (restarted by ACKs, up to 60 s total) ends it anyway.
 * A peer that broke the rules or hit OOM (bridge->broken) is cut off immediately with no drain. */
static void pipe_bridge_closed( struct pipe_end *end, unsigned int status )
{
    static const unsigned char disconnect[4] = { 0xff, 0xff, 0xff, 0xff };  /* PIPE_BRIDGE_DISCONNECT */
    struct pipe_bridge *bridge = (struct pipe_bridge *)end;

    if (!bridge->alive || bridge->draining) return;
    if (bridge->broken)
    {
        pipe_bridge_finish( bridge );
        return;
    }
    /* session 0's server end disconnected, which dropped what was not read: the session's client end is told so ahead
     * of the socket's end, and is disconnected as a local one is, not closed. Only a bridge of session 0's (peer_uid
     * set) sends it, and not between the parts of a message */
    if (status == STATUS_PIPE_DISCONNECTED && end->fd && bridge->peer_uid != (uid_t)-1 &&
        !bridge->tx_head_pos && !bridge->tx_ack_pos)
        send( get_unix_fd( end->fd ), disconnect, sizeof(disconnect), MSG_NOSIGNAL | MSG_DONTWAIT );
    pipe_bridge_flush( end );
    if (list_empty( &end->message_queue ) || !end->fd)
    {
        pipe_bridge_finish( bridge );
        return;
    }
    /* no local peer remains to deliver rx_data to; poll_event discards remaining in-window frames without malloc */
    free( bridge->rx_data );
    bridge->rx_data = NULL;
    bridge->draining = 1;
    pipe_bridge_update_events( end );
    bridge->drain_deadline = monotonic_time + (timeout_t)PIPE_BRIDGE_DRAIN_MAX_SECS * TICKS_PER_SEC;
    bridge->drain_timeout = add_timeout_user( -(timeout_t)PIPE_BRIDGE_DRAIN_IDLE_SECS * TICKS_PER_SEC,
                                              pipe_bridge_drain_timeout, bridge );
}

/* always read while connected (or draining queued data) so ACKs, disconnects and EOF are never blocked */
static void pipe_bridge_update_events( struct pipe_end *end )
{
    struct pipe_bridge *bridge = (struct pipe_bridge *)end;
    int events = 0;

    if (!bridge->alive || !end->fd) return;
    if (bridge->draining)
    {
        if (!list_empty( &end->message_queue )) events |= POLLIN;
    }
    else if (end->connection)
    {
        events |= POLLIN;
    }
    if (bridge->tx_ack_pos || bridge->ack_msgs_pending || bridge->tx_head_pos) events |= POLLOUT;
    else if (!list_empty( &end->message_queue ))
    {
        struct pipe_message *message = LIST_ENTRY( list_head( &end->message_queue ), struct pipe_message, entry );
        if (pipe_bridge_can_send( bridge, message->iosb->in_size )) events |= POLLOUT;
    }
    set_fd_events( end->fd, events );
}

/* send pending ACKs and what the bridge's peer wrote. Called from requests too, so it never ends the connection
 * itself: an error shows up as POLLERR or POLLHUP in pipe_bridge_poll_event */
static void pipe_bridge_flush( struct pipe_end *end )
{
    struct pipe_bridge *bridge = (struct pipe_bridge *)end;
    struct pipe_message *message;
    int sock, saved_ignore = ignore_reselect;
    data_size_t size;
    ssize_t ret;

    if (!bridge->alive || !end->fd) return;
    sock = get_unix_fd( end->fd );
    /* completing a writer reselects its queue, which would flush again from the middle of this loop */
    ignore_reselect = 1;
    if (bridge->tx_ack_pos)
    {
        if (!pipe_bridge_send_part( sock, bridge->tx_ack, sizeof(bridge->tx_ack), &bridge->tx_ack_pos )) goto out;
        bridge->tx_ack_pos = 0;
    }
    if (!bridge->tx_head_pos && bridge->ack_msgs_pending && !pipe_bridge_send_ack( bridge, sock )) goto out;
    while (!list_empty( &end->message_queue ))
    {
        message = LIST_ENTRY( list_head( &end->message_queue ), struct pipe_message, entry );
        size = message->iosb->in_size;
        if (!bridge->tx_head_pos)
        {
            if (bridge->ack_msgs_pending && !pipe_bridge_send_ack( bridge, sock )) break;
            if (!pipe_bridge_can_send( bridge, size )) break;
            put_le32( bridge->tx_head, size );
        }
        if (bridge->tx_head_pos < sizeof(bridge->tx_head))
        {
            if (!pipe_bridge_send_part( sock, bridge->tx_head, sizeof(bridge->tx_head), &bridge->tx_head_pos )) break;
        }
        while (message->read_pos < size)
        {
            ret = send( sock, (const char *)message->iosb->in_data + message->read_pos, size - message->read_pos,
                        MSG_NOSIGNAL | MSG_DONTWAIT );
            if (ret <= 0) break;
            message->read_pos += ret;
        }
        if (message->read_pos < size) break;
        bridge->tx_head_pos = 0;
        bridge->tx_unacked_msgs++;
        bridge->tx_in_flight_bytes += size;
        wake_message( message, size );
        free_message( message );
    }
out:
    ignore_reselect = saved_ignore;
    /* nothing left to send or to be read: a flush of the peer ends, also when what it waited for was a write that
     * was cancelled */
    if (list_empty( &end->message_queue ) && !bridge->tx_unacked_msgs && end->connection && end->connection->fd)
        fd_async_wake_up( end->connection->fd, ASYNC_TYPE_WAIT, STATUS_SUCCESS );
    pipe_bridge_update_events( end );
}

/* deliver one message from the other server to the bridge's peer; returns 0 on OOM so caller closes */
static int pipe_bridge_deliver( struct pipe_bridge *bridge )
{
    struct pipe_end *peer = bridge->pipe_end.connection;
    data_size_t size = bridge->rx_size;
    struct iosb *iosb;
    int queued = 0;

    if (peer && (iosb = create_data_iosb( bridge->rx_data, size )))
    {
        bridge->rx_data = NULL;  /* the iosb owns it */
        if (queue_message( peer, iosb )) queued = 1;
        release_object( iosb );
    }
    free( bridge->rx_data );
    bridge->rx_data = NULL;
    bridge->rx_head_pos = 0;
    bridge->rx_size = bridge->rx_pos = 0;
    if (!queued) return 0;
    /* account before reselect_read_queue, which may satisfy a pending read and decrement these at once */
    bridge->rx_unacked_msgs++;
    bridge->rx_unacked_bytes += size;
    reselect_read_queue( peer, 0 );
    return 1;
}

static void pipe_bridge_poll_event( struct fd *fd, int event )
{
    struct pipe_bridge *bridge = get_fd_user( fd );
    struct pipe_end *end = &bridge->pipe_end;
    int sock = get_unix_fd( fd );
    int budget = 64;
    unsigned int discard_left = 256 * 1024;
    ssize_t ret;

    if (event & POLLOUT) pipe_bridge_flush( end );
    while ((event & POLLIN) && bridge->alive && budget > 0 &&
           (bridge->draining ? !list_empty( &end->message_queue ) : end->connection != NULL))
    {
        if (bridge->rx_head_pos < sizeof(bridge->rx_head))
        {
            ret = recv( sock, bridge->rx_head + bridge->rx_head_pos, sizeof(bridge->rx_head) - bridge->rx_head_pos,
                        MSG_DONTWAIT );
            if (ret < 0 && (errno == EAGAIN || errno == EINTR)) break;
            if (ret <= 0) goto closed;
            bridge->rx_head_pos += ret;
            if (bridge->rx_head_pos < sizeof(bridge->rx_head)) continue;
            bridge->rx_size = get_le32( bridge->rx_head );
            /* a client's bridge: the server end disconnected. Session 0 takes it from no session (a client cannot
             * disconnect a server end): there it breaks the rules below */
            if (bridge->rx_size == PIPE_BRIDGE_DISCONNECT)
            {
                if (!bridge->draining && bridge->peer_uid == (uid_t)-1)
                {
                    pipe_end_disconnect( end, STATUS_PIPE_DISCONNECTED );  /* can free the bridge */
                    return;
                }
                goto broken;
            }
            if (bridge->rx_size == PIPE_BRIDGE_ACK)
            {
                bridge->rx_is_ack = 1;
                bridge->rx_pos = 0;
                bridge->rx_size = sizeof(bridge->rx_ack);
            }
            else
            {
                bridge->rx_is_ack = 0;
                if (bridge->rx_size > PIPE_BRIDGE_MAX_MESSAGE) goto broken;
                if (bridge->rx_unacked_msgs >= PIPE_BRIDGE_MAX_UNACKED_MSGS) goto broken;
                if (bridge->rx_unacked_bytes && (bridge->rx_size > PIPE_BRIDGE_MAX_QUEUED ||
                                                 bridge->rx_unacked_bytes > PIPE_BRIDGE_MAX_QUEUED - bridge->rx_size))
                    goto broken;
                bridge->rx_pos = 0;
                if (!bridge->draining && !(bridge->rx_data = malloc( bridge->rx_size ? bridge->rx_size : 1 )))
                    goto broken;
            }
        }
        if (bridge->rx_is_ack)
        {
            uint64_t ack_msgs, ack_bytes;

            ret = recv( sock, bridge->rx_ack + bridge->rx_pos, sizeof(bridge->rx_ack) - bridge->rx_pos, MSG_DONTWAIT );
            if (ret < 0 && (errno == EAGAIN || errno == EINTR)) break;
            if (ret <= 0) goto closed;
            bridge->rx_pos += ret;
            if (bridge->rx_pos < sizeof(bridge->rx_ack)) continue;
            ack_msgs = get_le64( bridge->rx_ack );
            ack_bytes = get_le64( bridge->rx_ack + 8 );
            bridge->rx_head_pos = 0;
            bridge->rx_is_ack = 0;
            bridge->rx_size = bridge->rx_pos = 0;
            if (!ack_msgs || ack_msgs > bridge->tx_unacked_msgs || ack_bytes > bridge->tx_in_flight_bytes ||
                (ack_msgs == bridge->tx_unacked_msgs && ack_bytes != bridge->tx_in_flight_bytes))
                goto broken;
            bridge->tx_unacked_msgs -= ack_msgs;
            bridge->tx_in_flight_bytes -= ack_bytes;
            pipe_bridge_reset_drain_timeout( bridge );
            pipe_bridge_flush( end );  /* completes the peer's flush when that was the last one */
            budget--;
            continue;
        }
        if (bridge->draining)
        {
            unsigned char discard[4096];

            while (bridge->rx_pos < bridge->rx_size)
            {
                size_t want = bridge->rx_size - bridge->rx_pos;
                if (want > sizeof(discard)) want = sizeof(discard);
                if (want > discard_left) want = discard_left;
                if (!want) break;
                ret = recv( sock, discard, want, MSG_DONTWAIT );
                if (ret < 0 && (errno == EAGAIN || errno == EINTR)) break;
                if (ret <= 0) goto closed;
                bridge->rx_pos += ret;
                discard_left -= ret;
            }
            if (bridge->rx_pos < bridge->rx_size) break;
            bridge->rx_unacked_msgs++;
            bridge->rx_unacked_bytes += bridge->rx_size;
            bridge->rx_head_pos = 0;
            bridge->rx_size = bridge->rx_pos = 0;
            budget--;
            continue;
        }
        if (bridge->rx_pos < bridge->rx_size)
        {
            ret = recv( sock, bridge->rx_data + bridge->rx_pos, bridge->rx_size - bridge->rx_pos, MSG_DONTWAIT );
            if (ret < 0 && (errno == EAGAIN || errno == EINTR)) break;
            if (ret <= 0) goto closed;
            bridge->rx_pos += ret;
            if (bridge->rx_pos < bridge->rx_size) continue;
        }
        if (!pipe_bridge_deliver( bridge )) goto broken;
        budget--;
    }
    if (bridge->draining)
    {
        if (!bridge->alive) return;
        if ((event & (POLLERR | POLLHUP)) || list_empty( &end->message_queue )) pipe_bridge_finish( bridge );
        else pipe_bridge_update_events( end );
        return;
    }
    /* the other server can have closed with more in the socket than one event's budget: the rest is read at the next
     * event (poll reports the hangup again), and the end of the data ends the connection */
    if ((!(event & (POLLERR | POLLHUP)) || ((event & POLLIN) && budget <= 0)) && bridge->alive && end->connection)
    {
        pipe_bridge_update_events( end );
        return;
    }
    goto closed;
broken:
    bridge->broken = 1;
closed:
    if (!bridge->alive) return;
    if (bridge->draining)
    {
        pipe_bridge_finish( bridge );
        return;
    }
    /* the other server closed the connection, or it broke the rules: end it on this side too (this can free the
     * bridge) */
    pipe_end_disconnect( end, STATUS_PIPE_BROKEN );
}

/* a bridge over sock (which it owns from now on, also on failure); it holds its own reference */
static struct pipe_bridge *create_pipe_bridge( struct named_pipe *pipe, int sock, data_size_t buffer_size )
{
    struct pipe_bridge *bridge;

    if (!(bridge = alloc_object( &pipe_bridge_ops )))
    {
        close( sock );
        return NULL;
    }
    init_pipe_end( &bridge->pipe_end, pipe, 0, buffer_size );
    list_add_tail( &bridges, &bridge->entry );
    bridge->pipe_end.state = FILE_PIPE_CONNECTED_STATE;
    bridge->alive = 1;
    bridge->draining = 0;
    bridge->broken = 0;
    bridge->drain_timeout = NULL;
    bridge->drain_deadline = 0;
    bridge->peer_uid = (uid_t)-1;
    bridge->tx_head_pos = bridge->tx_ack_pos = bridge->rx_head_pos = 0;
    bridge->rx_is_ack = 0;
    bridge->rx_data = NULL;
    bridge->rx_size = bridge->rx_pos = 0;
    bridge->tx_unacked_msgs = bridge->tx_in_flight_bytes = 0;
    bridge->rx_unacked_msgs = bridge->rx_unacked_bytes = 0;
    bridge->ack_msgs_pending = bridge->ack_bytes_pending = 0;
    if (!(bridge->pipe_end.fd = create_anonymous_fd( &pipe_bridge_fd_ops, sock, &bridge->pipe_end.obj, 0 )))
    {
        bridge->alive = 0;
        release_object( bridge );
        return NULL;
    }
    return bridge;
}

static const WCHAR lrpc_prefix[] = {'l','r','p','c','\\'};

static int name_starts( const WCHAR *name, data_size_t len, const WCHAR *start, data_size_t start_len )
{
    return len >= start_len && !memicmp_strW( name, start, start_len );
}

/* a name under lrpc\ (rpcrt4's ncalrpc endpoints) that a service names itself. Not the endpoints every session's
 * own rpcss has (epmapper, irpcss, irot), nor Wine's lsass (lsasspirpc: it reads and writes its callers' memory by
 * process id, so it serves its own server's processes only; bridged, it made secur32's DllMain wait for ever), nor
 * names made from a process id or an OXID (LRPC<pid>.<n>, COM's \pipe\OLE_<oxid>): process ids are per server, so
 * the same name in session 0 is another process. */
static int is_lrpc_pipe_name( const WCHAR *name, data_size_t len )
{
    static const WCHAR pipe_dir[] = {'p','i','p','e','\\'};
    static const WCHAR epmapper[] = {'e','p','m','a','p','p','e','r'};
    static const WCHAR irpcss[] = {'i','r','p','c','s','s'};
    static const WCHAR irot[] = {'i','r','o','t'};
    static const WCHAR lsass[] = {'l','s','a','s','s','p','i','r','p','c'};
    static const WCHAR ole[] = {'O','L','E','_'};
    static const WCHAR lrpc[] = {'L','R','P','C'};

    if (len <= sizeof(lrpc_prefix) || !name_starts( name, len, lrpc_prefix, sizeof(lrpc_prefix) )) return 0;
    name += ARRAY_SIZE(lrpc_prefix);
    len -= sizeof(lrpc_prefix);
    /* an endpoint \pipe\NAME: its first backslash is the prefix's last one, or it is there as well (BXSRV-35) */
    if (len >= sizeof(WCHAR) && *name == '\\')
    {
        name++;
        len -= sizeof(WCHAR);
    }
    if (name_starts( name, len, pipe_dir, sizeof(pipe_dir) ))
    {
        name += ARRAY_SIZE(pipe_dir);
        len -= sizeof(pipe_dir);
    }
    if (!len) return 0;
    if ((len == sizeof(epmapper) && name_starts( name, len, epmapper, len )) ||
        (len == sizeof(irpcss) && name_starts( name, len, irpcss, len )) ||
        (len == sizeof(irot) && name_starts( name, len, irot, len )) ||
        (len == sizeof(lsass) && name_starts( name, len, lsass, len )))
        return 0;
    return !name_starts( name, len, ole, sizeof(ole) ) && !name_starts( name, len, lrpc, sizeof(lrpc) );
}

/* a user's server: a name under WexSession0\ names a pipe of session 0. So does an ncalrpc endpoint (lrpc\...) that
 * this server does not have: on Windows one namespace serves every session, and a service in session 0 offers its
 * RPC interface to the users' programs that way (B17). The object stands for the pipe in the open. */
/* the object that stands for a pipe of another server in an open or a wait (T5.2, B284): name in that server */
static struct object *pipe_bridge_placeholder( const WCHAR *name, data_size_t len, int reverse )
{
    struct named_pipe_init_data data = { .maxinstances = 1, .outsize = 65536, .insize = 65536,
                                         .sharing = FILE_SHARE_READ | FILE_SHARE_WRITE,
                                         .flags = NAMED_PIPE_MESSAGE_STREAM_WRITE };
    struct named_pipe *pipe;

    /* B284: NMPWAIT_USE_DEFAULT_WAIT (rpcrt4's wait after ERROR_PIPE_BUSY) outlasts the X call's reply timeout */
    if (reverse) data.timeout = -(timeout_t)X_PIPE_DEFAULT_WAIT * TICKS_PER_SEC;
    if (!(pipe = alloc_object( &named_pipe_ops ))) return NULL;
    named_pipe_init( &pipe->obj, &data );
    if (!(pipe->s0_name = memdup( name, len )))
    {
        release_object( pipe );
        return NULL;
    }
    pipe->s0_len = len;
    pipe->s0_reverse = reverse;
    return &pipe->obj;
}

static struct object *pipe_bridge_lookup( struct unicode_str *name )
{
    static const WCHAR prefix[] = {'W','e','x','S','e','s','s','i','o','n','0','\\'};
    data_size_t prefix_len = sizeof(prefix);

    if (is_lrpc_pipe_name( name->str, name->len ))
    {
        if (creating_pipe) return NULL;  /* a server here makes its own endpoint */
        prefix_len = 0;  /* the same name there */
    }
    else if (name->len <= prefix_len || memicmp_strW( name->str, prefix, prefix_len )) return NULL;
    return pipe_bridge_placeholder( (const WCHAR *)((const char *)name->str + prefix_len), name->len - prefix_len, 0 );
}

/* B284, session 0: an ncalrpc endpoint that session 0 does not have may be a linked session's (R1: never a name that
 * is session 0's; a creation here makes its own) */
static struct object *pipe_reverse_lookup( struct unicode_str *name )
{
    if (creating_pipe || !is_lrpc_pipe_name( name->str, name->len ) ||
        !x_pipe_reverse_allowed( name->str, name->len ))
        return NULL;
    return pipe_bridge_placeholder( name->str, name->len, 1 );
}

/* a user's server: open a pipe of session 0 for the current thread */

/* B164: rights that could only change a bridged client's proxy end, never the other server's pipe, are not given:
 * refused when asked by name (a FIXME once), dropped from MAXIMUM_ALLOWED by pipe_bridge_client. 0 when refused, with
 * the error set (either direction, B284 C2) */
int pipe_bridge_request_ok( struct object *obj, unsigned int access )
{
    static const unsigned int proxy_rights = WRITE_DAC | WRITE_OWNER | ACCESS_SYSTEM_SECURITY;
    unsigned int instance, asked = pipe_client_request( obj, access, &instance ) | instance;

    if (!(access & MAXIMUM_ALLOWED) && (asked & proxy_rights))
    {
        static int warned;
        if (!warned++) fprintf( stderr, "FIXME: a bridged pipe's client end refuses %#x (a proxy's descriptor)\n",
                                asked & proxy_rights );
        set_error( STATUS_ACCESS_DENIED );
        return 0;
    }
    return 1;
}

static struct object *pipe_bridge_open_remote( struct named_pipe *pipe, unsigned int access, unsigned int options )
{
    struct token *token = current->token ? current->token : current->process->token;
    unsigned int granted = 0, server_pid = 0;
    int sock;

    if (!token)
    {
        set_error( STATUS_ACCESS_DENIED );
        return NULL;
    }
    if (!pipe_bridge_request_ok( &pipe->obj, access )) return NULL;
    /* B104: the opener's quality of service goes with it; session 0's server impersonates it no higher */
    if ((sock = session0_open_pipe( token, pipe->s0_name, pipe->s0_len, access, open_file_sqos, &granted,
                                    &server_pid )) == -1)
        return NULL;
    /* GetNamedPipeServerProcessId: session 0's process, as session 0 answered. Session 0's ids come from blocks no
     * session's server has (R6), so it names no process here; it stays after the server closes, as a local one.
     * GetNamedPipeServerSessionId: the pipe is session 0's */
    return pipe_bridge_client( &pipe->obj, sock, access, granted, server_pid, 0, options );
}

/* the client end of a bridged open, either direction (T5.2, B284 C2): its peer is a bridge over sock (owned from now
 * on), its grant what the other server granted, narrowed to what was asked (B164), its descriptor the proxy's (B183) */
struct object *pipe_bridge_client( struct object *obj, int sock, unsigned int access, unsigned int granted,
                                   unsigned int server_pid, unsigned int server_session, unsigned int options )
{
    static const unsigned int proxy_rights = WRITE_DAC | WRITE_OWNER | ACCESS_SYSTEM_SECURITY;
    struct named_pipe *pipe = (struct named_pipe *)obj;
    struct security_descriptor *sd;
    struct pipe_bridge *bridge;
    struct pipe_end *client;
    unsigned int asked, instance;

    assert( obj->ops == &named_pipe_ops );
    asked = pipe_client_request( &pipe->obj, access, &instance ) | instance;
    /* the other server checked the request as a local open is checked (pipe_client_check); its grant is narrowed to
     * what was asked all the same (cheap, and it catches our own bugs) */
    if (!(access & MAXIMUM_ALLOWED)) granted &= asked;
    granted &= ~proxy_rights;
    if (!(sd = make_proxy_sd( granted )))  /* B183: the one proxy descriptor */
    {
        close( sock );
        return NULL;
    }
    if (!(bridge = create_pipe_bridge( pipe, sock, pipe->insize )))
    {
        free( sd );
        return NULL;
    }
    if (!(client = create_pipe_client( pipe, pipe->outsize, options )))
    {
        free( sd );
        pipe_end_disconnect( &bridge->pipe_end, STATUS_PIPE_BROKEN );  /* frees the bridge */
        return NULL;
    }
    client->bridged_sd = sd;
    client->server_session = server_session;
    client->server_pid = server_pid;
    client->connection = &bridge->pipe_end;
    bridge->pipe_end.connection = client;
    pipe_bridge_update_events( &bridge->pipe_end );
    return &client->obj;
}

/* session 0: the pipes that a session may open here (1), those only a session with a session link may (2), and those
 * only a session's system role may, over its session link (3) */
static int pipe_bridge_allowed( const WCHAR *name, data_size_t len )
{
    static const WCHAR svcctl[] = {'s','v','c','c','t','l'};
    static const WCHAR broker[] = {'w','e','x','e','l','e','v','a','t','e','.','r','9'};  /* E1 R9's B0 */
    static const WCHAR eventlog[] = {'e','v','e','n','t','l','o','g'};  /* the EventLog service (L1) */
    static const WCHAR accounts[] = {'a','c','c','o','u','n','t','s'};  /* the accounts service (H1) */
    static const WCHAR msiserver[] = {'w','e','x','m','s','i','s','e','r','v','e','r'};  /* msi's SYSTEM host (B108) */

    if (len == sizeof(svcctl) && !memicmp_strW( name, svcctl, len )) return 1;
    if (len == sizeof(eventlog) && !memicmp_strW( name, eventlog, len )) return 2;  /* link_bound_token needs the link */
    if (len == sizeof(accounts) && !memicmp_strW( name, accounts, len )) return 2;
    /* the service checks its callers itself, by the class of link_bound_token's token (an elevated administrator only) */
    if (len == sizeof(msiserver) && !memicmp_strW( name, msiserver, len )) return 2;
    /* B132: the session's agent only (a session's system role, WEX_CALLER_SESSION_SYSTEM): refused here, before it
     * takes one of B0's instances, so that no other caller can hold them (r9_idle_clients_do_not_hold_broker) */
    if (len == sizeof(broker) && !memicmp_strW( name, broker, len )) return 3;
    /* a service's ncalrpc endpoint: the pipe's descriptor decides, and the service checks its callers itself */
    if (is_lrpc_pipe_name( name, len )) return 1;
    return 0;
}

/* session 0: connect a session's opener (described by token) to a listening instance of the named pipe, over sock
 * (owned from now on); the status for the session's server */
/* session 0: the pipe NAME that a session's program may reach (a name on the list, or an ncalrpc endpoint of a
 * linked session's server); NULL with *status set */
static struct named_pipe *pipe_bridge_find( const WCHAR *name, data_size_t len, uid_t uid, int session, int reverse,
                                            unsigned int *status )
{
    static const WCHAR device[] = {'\\','D','e','v','i','c','e','\\','N','a','m','e','d','P','i','p','e','\\'};
    struct object_params params = { .ops = &named_pipe_ops, .attr = OBJ_CASE_INSENSITIVE };
    struct named_pipe *pipe;
    WCHAR *path;
    int allowed = 0;

    /* B284 (R6): towards a session's server only ncalrpc endpoints, never session 0's own list */
    if (reverse) allowed = len && !(len % sizeof(WCHAR)) && is_lrpc_pipe_name( name, len );
    if (!len || len % sizeof(WCHAR) || !(allowed = reverse ? allowed : pipe_bridge_allowed( name, len )) ||
        (allowed >= 2 && session < 0))
    {
        fprintf( stderr, "session0: pipe open refused for uid %u: %s\n", (unsigned int)uid,
                 allowed >= 2 ? "the server has no session link" : "the name is not on the list" );
        *status = STATUS_ACCESS_DENIED;
        return NULL;
    }
    if (!(path = malloc( sizeof(device) + len )))
    {
        *status = STATUS_NO_MEMORY;
        return NULL;
    }
    memcpy( path, device, sizeof(device) );
    memcpy( (char *)path + sizeof(device), name, len );
    params.name.str = path;
    params.name.len = sizeof(device) + len;
    clear_error();
    pipe = open_named_object( &params );
    free( path );
    if (!pipe) *status = get_error() ? get_error() : STATUS_OBJECT_NAME_NOT_FOUND;
    /* B284 (R6): never a pipe of a third server: a stand-in that this server's lookup made (T5.2's in a user's
     * server, B284's in session 0) is not here; a bridged open is never bridged on */
    else if (pipe->s0_name)
    {
        release_object( pipe );
        *status = STATUS_OBJECT_NAME_NOT_FOUND;
        return NULL;
    }
    /* an ncalrpc endpoint that a per-session service's process made (its token's marker, set by services.exe):
     * every session runs its own instance, so a session that lacks its own must not reach session 0's (Wine's
     * per-session services check no callers, and on Windows they are one service). As if it were not here. The
     * listed pipes are session 0's by design and keep being bridged. */
    else if (is_lrpc_pipe_name( name, len ) && pipe->creator && token_is_session_service( pipe->creator->token ))
    {
        static unsigned int refused;

        /* counted, not logged each time: a client polling for its endpoint would flood the log */
        if (!(refused++ % 1000))
            fprintf( stderr, "session0: pipe open refused for uid %u: a per-session service's endpoint (%u so far)\n",
                     (unsigned int)uid, refused );
        release_object( pipe );
        *status = STATUS_OBJECT_NAME_NOT_FOUND;
        return NULL;
    }
    return pipe;
}

/* session 0: whether a session's program waiting for the pipe NAME finds it here (no instance is taken) */
unsigned int pipe_bridge_query( const WCHAR *name, data_size_t len, uid_t uid, int session )
{
    unsigned int status = STATUS_SUCCESS;
    struct named_pipe *pipe = pipe_bridge_find( name, len, uid, session, 0, &status );

    if (pipe) release_object( pipe );
    return status;
}

/* B284, a user's server: whether it has the ncalrpc endpoint NAME, for session 0's wait (no instance is taken) */
unsigned int pipe_reverse_query( const WCHAR *name, data_size_t len, uid_t uid )
{
    unsigned int status = STATUS_SUCCESS;
    struct named_pipe *pipe = pipe_bridge_find( name, len, uid, 0, 1, &status );

    if (pipe) release_object( pipe );
    return status;
}

/* connect an opener of another server (its token as this server bound it) to a listening instance of the pipe NAME
 * here, over sock (owned from now on). T5.2: session 0, for a session's opener (session: the opener's server's);
 * B284 (reverse, C2): a user's server, for session 0's opener (session 0, client_pid one of session 0's ids, no
 * lease). *server_session: the session of the server end's process */
unsigned int pipe_bridge_accept( struct token *token, const WCHAR *name, data_size_t len, int sock, uid_t uid,
                                 int session, int reverse, unsigned int client_pid, unsigned int lease,
                                 unsigned int access, unsigned int sqos, unsigned int *granted,
                                 unsigned int *server_pid, unsigned int *server_session )
{
    /* B164: the client's own request (access), checked as a local open is (pipe_client_check, B179), with the
     * link-bound token; before, a fixed mask */
    unsigned int count = 0, status = STATUS_SUCCESS;
    struct pipe_bridge *bridge, *other;
    struct pipe_server *server;
    struct named_pipe *pipe;

    LIST_FOR_EACH_ENTRY( other, &bridges, struct pipe_bridge, entry )
        if (other->peer_uid == uid) count++;
    if (count >= PIPE_BRIDGE_MAX_PER_USER)
    {
        close( sock );
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    if (!(pipe = pipe_bridge_find( name, len, uid, session, reverse, &status )))
    {
        close( sock );
        return status;
    }
    /* a pipe for a session's system role only: what session 0 mapped (WEX_CALLER_SESSION_SYSTEM). Development mode
     * maps nothing and trusts its own uid (T1 runs every session as one account and opens the name from a program as
     * a carrier for the bridge's checks): there the name stays a rule 2 pipe, as before B132 */
    if (!reverse && pipe_bridge_allowed( name, len ) == 3 && !session0_dev_mode() &&
        token_caller_class( token ) != WEX_CALLER_SESSION_SYSTEM)
    {
        fprintf( stderr, "session0: pipe open refused for uid %u: only a session's system role opens this pipe\n",
                 (unsigned int)uid );
        release_object( pipe );
        close( sock );
        return STATUS_ACCESS_DENIED;
    }
    /* the sharing by the generic rights asked, as named_pipe_open_file */
    if (!pipe_client_check( token, pipe, access, granted ) ||
        ((access & GENERIC_READ) && !(pipe->sharing & FILE_SHARE_READ)) ||
        ((access & GENERIC_WRITE) && !(pipe->sharing & FILE_SHARE_WRITE)))
    {
        fprintf( stderr, "session0: pipe open refused for uid %u: the pipe's descriptor or sharing (access %x, %x)\n",
                 (unsigned int)uid, access, pipe->sharing );
        release_object( pipe );
        close( sock );
        return STATUS_ACCESS_DENIED;
    }
    if (list_empty( &pipe->listeners ))
    {
        release_object( pipe );
        close( sock );
        return STATUS_PIPE_NOT_AVAILABLE;
    }
    if (!(bridge = create_pipe_bridge( pipe, sock, pipe->outsize )))
    {
        release_object( pipe );
        return STATUS_NO_MEMORY;
    }
    bridge->peer_uid = uid;
    bridge->pipe_end.client_token = (struct token *)grab_object( token );
    server = LIST_ENTRY( list_head( &pipe->listeners ), struct pipe_server, entry );
    async_wake_up( &server->listen_q, STATUS_SUCCESS );
    server->pipe_end.state = FILE_PIPE_CONNECTED_STATE;
    server->pipe_end.connection = &bridge->pipe_end;
    bridge->pipe_end.connection = &server->pipe_end;
    bridge->pipe_end.server_pid = server->pipe_end.server_pid;
    *server_pid = server->pipe_end.server_pid;  /* for the session's client end (the reply's flags) */
    *server_session = server->pipe_end.server_session;
    bridge->pipe_end.server_session = server->pipe_end.server_session;
    /* B147: the server end keeps the bridged client's bound token too, for impersonation after it leaves */
    if (server->pipe_end.imp_token) release_object( server->pipe_end.imp_token );
    server->pipe_end.imp_token = (struct token *)grab_object( token );
    /* B104: the opener's quality of service, from its server (before: none, so any level the server may have). The
     * bound token is a copy made at the open, so a dynamic client is seen as at its open (a static one's rule) */
    bridge->pipe_end.client_sqos = sqos;
    server->pipe_end.client_sqos = sqos;
    /* the opener is a process of another server. Its id comes from a block session 0 leased to that server (R6), so
       it names no process here and is unique on the machine; 0 when the opener's server gave none that session 0
       could check (also no stale id of an earlier client) */
    bridge->pipe_end.client_pid = client_pid;
    server->pipe_end.client_pid = client_pid;
    if (server->pipe_end.client_held) release_object( server->pipe_end.client_held );
    server->pipe_end.client_held = NULL;  /* the lease guards a bridged id */
    bridge->pipe_end.client_lease = client_pid ? lease : 0;
    server->pipe_end.client_lease = bridge->pipe_end.client_lease;
    /* B284: session 0's opener is of session 0 */
    bridge->pipe_end.client_session = reverse ? 0 : session > 0 ? session : PIPE_SESSION_UNKNOWN;
    server->pipe_end.client_session = bridge->pipe_end.client_session;  /* R9: the session of the opener's server */
    list_remove( &server->entry );
    release_object( pipe );
    pipe_bridge_update_events( &bridge->pipe_end );
    return STATUS_SUCCESS;
}

/* WineExplorer (H3): the class of a service's caller: the client of a pipe connection (the server end's), or a token */
DECL_HANDLER(get_caller_class)
{
    if (req->is_pipe)
    {
        struct pipe_server *server = (struct pipe_server *)get_handle_obj( current->process, req->handle, 0,
                                                                           &pipe_server_ops );
        struct pipe_end *client;

        if (!server) return;
        if (!(client = server->pipe_end.connection)) set_error( STATUS_PIPE_DISCONNECTED );
        /* the token the client opened with (a bridge's: the link-bound description) */
        else reply->caller_class = token_caller_class( client->client_token ? client->client_token : client->client_primary );
        release_object( server );
    }
    else
    {
        struct token *token = get_token_obj( current->process, req->handle, TOKEN_QUERY );

        if (!token) return;
        reply->caller_class = token_caller_class( token );
        release_object( token );
    }
}

/* WineExplorer (H1): the accounts service forwards one request of a client of its reserved pipe to the root helper.
 * Only an instance made under the reservation, connected to a session's program through the bridge with a link-bound
 * description; the verdict and the uid come from that connection, never from the service. The body is the client's
 * own bytes: a part of the message the service last read whole, and each message is forwarded once (A3) */
DECL_HANDLER(accounts_forward)
{
    struct pipe_server *server = (struct pipe_server *)get_handle_obj( current->process, req->pipe, 0,
                                                                       &pipe_server_ops );
    struct pipe_end *client;
    struct object *call;
    unsigned int verdict;

    if (!server) return;
    client = server->pipe_end.connection;
    if (!server->reserved || !client || client->obj.ops != &pipe_bridge_ops || !client->client_token ||
        !token_is_link_bound( client->client_token ) || ((struct pipe_bridge *)client)->peer_uid == (uid_t)-1)
    {
        release_object( server );
        set_error( STATUS_ACCESS_DENIED );
        return;
    }
    if (!server->pipe_end.acc_valid || req->offset > server->pipe_end.acc_len ||
        req->length > server->pipe_end.acc_len - req->offset)
    {
        release_object( server );
        set_error( server->pipe_end.acc_valid ? STATUS_INVALID_PARAMETER : STATUS_INVALID_DEVICE_STATE );
        return;
    }
    server->pipe_end.acc_valid = 0;  /* one forward per message */
    switch (token_caller_class( client->client_token ))
    {
    case WEX_CALLER_ELEVATED_ADMIN: verdict = WEX_ACCOUNTS_VERDICT_ELEVATED; break;
    case WEX_CALLER_USER:
    case WEX_CALLER_SESSION_SYSTEM: verdict = WEX_ACCOUNTS_VERDICT_USER; break;  /* as before that class existed */
    default:                        verdict = WEX_ACCOUNTS_VERDICT_NONE; break;
    }
    if ((call = accounts_call_start( req->op, verdict, ((struct pipe_bridge *)client)->peer_uid,
                                     req->length ? server->pipe_end.acc_msg + req->offset : "", req->length )))
    {
        reply->call = alloc_handle( current->process, call, SYNCHRONIZE, 0 );
        release_object( call );
    }
    release_object( server );
}
