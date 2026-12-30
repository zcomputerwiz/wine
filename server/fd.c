/*
 * Server-side file descriptor management
 *
 * Copyright (C) 2000, 2003 Alexandre Julliard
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
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdint.h>
#include <poll.h>
#ifdef HAVE_LINUX_MAJOR_H
#include <linux/major.h>
#endif
#ifdef HAVE_SYS_STATVFS_H
#include <sys/statvfs.h>
#endif
#ifdef HAVE_SYS_VFS_H
/* Work around a conflict with Solaris' system list defined in sys/list.h. */
#define list SYSLIST
#define list_next SYSLIST_NEXT
#define list_prev SYSLIST_PREV
#define list_head SYSLIST_HEAD
#define list_tail SYSLIST_TAIL
#define list_move_tail SYSLIST_MOVE_TAIL
#define list_remove SYSLIST_REMOVE
#include <sys/vfs.h>
#undef list
#undef list_next
#undef list_prev
#undef list_head
#undef list_tail
#undef list_move_tail
#undef list_remove
#endif
#ifdef HAVE_SYS_PARAM_H
#include <sys/param.h>
#endif
#ifdef HAVE_SYS_MOUNT_H
#include <sys/mount.h>
#endif
#ifdef HAVE_SYS_STATFS_H
#include <sys/statfs.h>
#endif
#ifdef HAVE_SYS_SYSCTL_H
#include <sys/sysctl.h>
#endif
#ifdef HAVE_SYS_EVENT_H
#include <sys/event.h>
#undef LIST_INIT
#undef LIST_ENTRY
#endif
#include <sys/stat.h>
#include <sys/time.h>
#ifdef MAJOR_IN_MKDEV
#include <sys/mkdev.h>
#elif defined(MAJOR_IN_SYSMACROS)
#include <sys/sysmacros.h>
#endif
#include <sys/types.h>
#include <unistd.h>
#ifdef HAVE_SYS_SYSCALL_H
#include <sys/syscall.h>
#endif
#ifdef HAVE_SYS_XATTR_H
#include <sys/xattr.h>
#endif
#ifdef HAVE_SYS_EXTATTR_H
#undef XATTR_ADDITIONAL_OPTIONS
#include <sys/extattr.h>
#endif

#include "ntstatus.h"
#include "object.h"
#include "file.h"
#include "handle.h"
#include "process.h"
#include "request.h"
#include "sysrun.h"
#include "session0.h"
#include "e1s_profile.h"
#include "security.h"

#include "winternl.h"
#include "winioctl.h"
#include "ddk/ntifs.h"
#include "ddk/wdm.h"

#if defined(HAVE_SYS_EPOLL_H) && defined(HAVE_EPOLL_CREATE)
# include <sys/epoll.h>
# define USE_EPOLL
#endif /* HAVE_SYS_EPOLL_H && HAVE_EPOLL_CREATE */

#if defined(HAVE_PORT_H) && defined(HAVE_PORT_CREATE)
# include <port.h>
# define USE_EVENT_PORTS
#endif /* HAVE_PORT_H && HAVE_PORT_CREATE */

/* Because of the stupid Posix locking semantics, we need to keep
 * track of all file descriptors referencing a given file, and not
 * close a single one until all the locks are gone (sigh).
 */

/* file descriptor object */

/* closed_fd is used to keep track of the unix fd belonging to a closed fd object */
struct closed_fd
{
    struct list     entry;      /* entry in inode closed list */
    int             unix_fd;    /* the unix file descriptor */
    unsigned int    disp_flags; /* the disposition flags */
    char           *unix_name;  /* name to unlink on close, points to parent fd unix_name */
    int             sysrun;     /* where its name is, for an elevated program (SYSRUN_FD_*) */
};

struct fd
{
    struct object        obj;         /* object header */
    const struct fd_ops *fd_ops;      /* file descriptor operations */
    struct object       *sync;        /* sync object for wait/signal */
    struct inode        *inode;       /* inode that this fd belongs to */
    struct list          inode_entry; /* entry in inode fd list */
#if defined(WEX_E1S13_HKU_TEST) && defined(__linux__)
    struct list          e1s_profile_entry; /* includes anonymous/imported files */
#endif
    struct closed_fd    *closed;      /* structure to store the unix fd at destroy time */
    struct object       *user;        /* object using this file descriptor */
    struct list          locks;       /* list of locks on this fd */
    client_ptr_t         map_addr;    /* default mapping address for PE files */
    mem_size_t           map_size;    /* mapping size for PE files */
    unsigned int         access;      /* file access (FILE_READ_DATA etc.) */
    unsigned int         options;     /* file options (FILE_DELETE_ON_CLOSE, FILE_SYNCHRONOUS...) */
    unsigned int         sharing;     /* file sharing mode */
    unsigned int         owner_limit; /* B300: opened for the owner's rights only: these */
    unsigned int         confined_access;/* B369: what a confined token's open was granted, with MAXIMUM_ALLOWED as mark; 0: not one */
    char                *unix_name;   /* unix file name */
    WCHAR               *nt_name;     /* NT file name */
    data_size_t          nt_namelen;  /* length of NT file name */
    int                  unix_fd;     /* unix file descriptor */
    unsigned int         no_fd_status;/* status to return when unix_fd is -1 */
    unsigned int         cacheable :1;/* can the fd be cached on the client side? */
    unsigned int         fs_locks :1; /* can we use filesystem locks for this fd? */
    int                  poll_index;  /* index of fd in poll array */
    struct async_queue   read_q;      /* async readers of this fd */
    struct async_queue   write_q;     /* async writers of this fd */
    struct async_queue   wait_q;      /* other async waiters of this fd */
    struct completion   *completion;  /* completion object attached to this fd */
    apc_param_t          comp_key;    /* completion key to set in completion events */
    unsigned int         comp_flags;  /* completion flags */
};

static void fd_dump( struct object *obj, int verbose );
static struct object *fd_get_sync( struct object *obj );
static void fd_destroy( struct object *obj );
#if defined(WEX_E1S13_HKU_TEST) && defined(__linux__)
static struct list e1s_profile_fds = LIST_INIT(e1s_profile_fds);
#endif

static const struct object_ops fd_ops =
{
    .size     = sizeof(struct fd),
    .type     = &no_type,
    .dump     = fd_dump,
    .get_sync = fd_get_sync,
    .destroy  = fd_destroy,
};

/* device object */

#define DEVICE_HASH_SIZE 7
#define INODE_HASH_SIZE 17

struct device
{
    struct object       obj;        /* object header */
    struct list         entry;      /* entry in device hash list */
    dev_t               dev;        /* device number */
    int                 removable;  /* removable device? (or -1 if unknown) */
    struct list         inode_hash[INODE_HASH_SIZE];  /* inodes hash table */
};

static void device_dump( struct object *obj, int verbose );
static void device_destroy( struct object *obj );

static const struct object_ops device_ops =
{
    .size    = sizeof(struct device),
    .type    = &no_type,
    .dump    = device_dump,
    .destroy = device_destroy,
};

/* inode object */

struct inode
{
    struct object       obj;        /* object header */
    struct list         entry;      /* inode hash list entry */
    struct device      *device;     /* device containing this inode */
    ino_t               ino;        /* inode number */
    struct list         open;       /* list of open file descriptors */
    struct list         locks;      /* list of file locks */
    struct list         closed;     /* list of file descriptors to close at destroy time */
};

static void inode_dump( struct object *obj, int verbose );
static void inode_destroy( struct object *obj );

static const struct object_ops inode_ops =
{
    .size    = sizeof(struct inode),
    .type    = &no_type,
    .dump    = inode_dump,
    .destroy = inode_destroy,
};

/* file lock object */

struct file_lock
{
    struct object       obj;         /* object header */
    struct object      *sync;        /* sync object for wait/signal */
    struct fd          *fd;          /* fd owning this lock */
    struct list         fd_entry;    /* entry in list of locks on a given fd */
    struct list         inode_entry; /* entry in inode list of locks */
    int                 shared;      /* shared lock? */
    file_pos_t          start;       /* locked region is interval [start;end) */
    file_pos_t          end;
    struct process     *process;     /* process owning this lock */
    struct list         proc_entry;  /* entry in list of locks owned by the process */
};

static void file_lock_dump( struct object *obj, int verbose );
static struct object *file_lock_get_sync( struct object *obj );
static void file_lock_destroy( struct object *obj );

static const struct object_ops file_lock_ops =
{
    .size     = sizeof(struct file_lock),
    .type     = &no_type,
    .dump     = file_lock_dump,
    .get_sync = file_lock_get_sync,
    .destroy  = file_lock_destroy,
};


#define OFF_T_MAX       (~((file_pos_t)1 << (8*sizeof(off_t)-1)))
#define FILE_POS_T_MAX  (~(file_pos_t)0)

static file_pos_t max_unix_offset = OFF_T_MAX;

#define DUMP_LONG_LONG(val) do { \
    if (sizeof(val) > sizeof(unsigned long) && (val) > ~0UL) \
        fprintf( stderr, "%lx%08lx", (unsigned long)((unsigned long long)(val) >> 32), (unsigned long)(val) ); \
    else \
        fprintf( stderr, "%lx", (unsigned long)(val) ); \
  } while (0)



/****************************************************************/
/* timeouts support */

struct timeout_user
{
    struct list           entry;      /* entry in sorted timeout list */
    abstime_t             when;       /* timeout expiry */
    timeout_callback      callback;   /* callback function */
    void                 *private;    /* callback private data */
};

static struct list abs_timeout_list = LIST_INIT(abs_timeout_list); /* sorted absolute timeouts list */
static struct list rel_timeout_list = LIST_INIT(rel_timeout_list); /* sorted relative timeouts list */
timeout_t current_time;
timeout_t monotonic_time;

struct _KUSER_SHARED_DATA *user_shared_data = NULL;
static const timeout_t user_shared_data_timeout = 16 * 10000;

static void atomic_store_ulong(volatile ULONG *ptr, ULONG value)
{
    /* on x86 there should be total store order guarantees, so volatile is
     * enough to ensure the stores aren't reordered by the compiler, and then
     * they will always be seen in-order from other CPUs. On other archs, we
     * need atomic intrinsics to guarantee that. */
#if defined(__i386__) || defined(__x86_64__)
    *ptr = value;
#else
    __atomic_store_n(ptr, value, __ATOMIC_SEQ_CST);
#endif
}

static void atomic_store_long(volatile LONG *ptr, LONG value)
{
#if defined(__i386__) || defined(__x86_64__)
    *ptr = value;
#else
    __atomic_store_n(ptr, value, __ATOMIC_SEQ_CST);
#endif
}

static void set_user_shared_data_time(void)
{
    timeout_t tick_count = monotonic_time / 10000;
    static timeout_t last_timezone_update, last_timezone_bias = 65535, adjusted_timezone_bias;
    static int current_year = -1, last_isdst = -1;
    timeout_t timezone_bias;
    struct tm *tm, tm1, tm2;
    time_t now;

    if (monotonic_time - last_timezone_update > TICKS_PER_SEC)
    {
        now = time( NULL );
        tm = gmtime( &now );
        timezone_bias = mktime( tm ) - now;
        tm = localtime( &now );
        /* also redo the DST adjustment when DST starts/ends: a long-running server (a desktop session)
         * would otherwise keep the bias it computed at start until the year changes */
        if (current_year != tm->tm_year || last_timezone_bias != timezone_bias || last_isdst != tm->tm_isdst)
        {
            current_year = tm->tm_year;
            last_isdst = tm->tm_isdst;
            last_timezone_bias = adjusted_timezone_bias = timezone_bias;
            if (tm->tm_isdst)
            {
                tm1 = tm2 = *tm;
                tm1.tm_isdst = 0;
                tm2.tm_isdst = 1;
                adjusted_timezone_bias += mktime(&tm1) < mktime(&tm2) ? 3600 : -3600;
            }
        }
        timezone_bias = adjusted_timezone_bias;
        timezone_bias *= TICKS_PER_SEC;

        atomic_store_long(&user_shared_data->TimeZoneBias.High2Time, timezone_bias >> 32);
        atomic_store_ulong(&user_shared_data->TimeZoneBias.LowPart, timezone_bias);
        atomic_store_long(&user_shared_data->TimeZoneBias.High1Time, timezone_bias >> 32);

        last_timezone_update = monotonic_time;
    }

    atomic_store_long(&user_shared_data->SystemTime.High2Time, current_time >> 32);
    atomic_store_ulong(&user_shared_data->SystemTime.LowPart, current_time);
    atomic_store_long(&user_shared_data->SystemTime.High1Time, current_time >> 32);

    atomic_store_long(&user_shared_data->InterruptTime.High2Time, monotonic_time >> 32);
    atomic_store_ulong(&user_shared_data->InterruptTime.LowPart, monotonic_time);
    atomic_store_long(&user_shared_data->InterruptTime.High1Time, monotonic_time >> 32);

    atomic_store_long(&user_shared_data->TickCount.High2Time, tick_count >> 32);
    atomic_store_ulong(&user_shared_data->TickCount.LowPart, tick_count);
    atomic_store_long(&user_shared_data->TickCount.High1Time, tick_count >> 32);
    atomic_store_ulong(&user_shared_data->TickCountLowDeprecated, tick_count);
}

void set_current_time(void)
{
    static const timeout_t ticks_1601_to_1970 = (timeout_t)86400 * (369 * 365 + 89) * TICKS_PER_SEC;
    struct timeval now;
    gettimeofday( &now, NULL );
    current_time = (timeout_t)now.tv_sec * TICKS_PER_SEC + now.tv_usec * 10 + ticks_1601_to_1970;
    monotonic_time = monotonic_counter();
    if (user_shared_data) set_user_shared_data_time();
}

/* add a timeout user */
struct timeout_user *add_timeout_user( timeout_t when, timeout_callback func, void *private )
{
    struct timeout_user *user;
    struct list *ptr;

    if (!(user = mem_alloc( sizeof(*user) ))) return NULL;
    user->when     = timeout_to_abstime( when );
    user->callback = func;
    user->private  = private;

    /* Now insert it in the linked list */

    if (user->when > 0)
    {
        LIST_FOR_EACH( ptr, &abs_timeout_list )
        {
            struct timeout_user *timeout = LIST_ENTRY( ptr, struct timeout_user, entry );
            if (timeout->when >= user->when) break;
        }
    }
    else
    {
        LIST_FOR_EACH( ptr, &rel_timeout_list )
        {
            struct timeout_user *timeout = LIST_ENTRY( ptr, struct timeout_user, entry );
            if (timeout->when <= user->when) break;
        }
    }
    list_add_before( ptr, &user->entry );
    return user;
}

/* remove a timeout user */
void remove_timeout_user( struct timeout_user *user )
{
    list_remove( &user->entry );
    free( user );
}

/* return a text description of a timeout for debugging purposes */
const char *get_timeout_str( timeout_t timeout )
{
    static char buffer[64];
    long secs, nsecs;

    if (!timeout) return "0";
    if (timeout == TIMEOUT_INFINITE) return "infinite";

    if (timeout < 0)  /* relative */
    {
        secs = -timeout / TICKS_PER_SEC;
        nsecs = -timeout % TICKS_PER_SEC;
        snprintf( buffer, sizeof(buffer), "+%ld.%07ld", secs, nsecs );
    }
    else  /* absolute */
    {
        secs = (timeout - current_time) / TICKS_PER_SEC;
        nsecs = (timeout - current_time) % TICKS_PER_SEC;
        if (nsecs < 0)
        {
            nsecs += TICKS_PER_SEC;
            secs--;
        }
        if (secs >= 0)
            snprintf( buffer, sizeof(buffer), "%x%08x (+%ld.%07ld)",
                      (unsigned int)(timeout >> 32), (unsigned int)timeout, secs, nsecs );
        else
            snprintf( buffer, sizeof(buffer), "%x%08x (-%ld.%07ld)",
                      (unsigned int)(timeout >> 32), (unsigned int)timeout,
                      -(secs + 1), TICKS_PER_SEC - nsecs );
    }
    return buffer;
}


/****************************************************************/
/* poll support */

static struct fd **poll_users;              /* users array */
static struct pollfd *pollfd;               /* poll fd array */
static int nb_users;                        /* count of array entries actually in use */
static int active_users;                    /* current number of active users */
static int allocated_users;                 /* count of allocated entries in the array */
static struct fd **freelist;                /* list of free entries in the array */

static int get_next_timeout( struct timespec *ts );

static inline void fd_poll_event( struct fd *fd, int event )
{
    if (fd->fd_ops->poll_event) fd->fd_ops->poll_event( fd, event );
    else default_poll_event( fd, event );
}

#ifdef USE_EPOLL

static int epoll_fd = -1;

static inline void init_epoll(void)
{
    epoll_fd = epoll_create( 128 );
}

/* set the events that epoll waits for on this fd; helper for set_fd_events */
static inline void set_fd_epoll_events( struct fd *fd, int user, int events )
{
    struct epoll_event ev;
    int ctl;

    if (epoll_fd == -1) return;

    if (events == -1)  /* stop waiting on this fd completely */
    {
        if (pollfd[user].fd == -1) return;  /* already removed */
        ctl = EPOLL_CTL_DEL;
    }
    else if (pollfd[user].fd == -1)
    {
        ctl = EPOLL_CTL_ADD;
    }
    else
    {
        if (pollfd[user].events == events) return;  /* nothing to do */
        ctl = EPOLL_CTL_MOD;
    }

    ev.events = events;
    memset(&ev.data, 0, sizeof(ev.data));
    ev.data.u32 = user;

    if (epoll_ctl( epoll_fd, ctl, fd->unix_fd, &ev ) == -1)
    {
        if (errno == ENOMEM)  /* not enough memory, give up on epoll */
        {
            close( epoll_fd );
            epoll_fd = -1;
        }
        else perror( "epoll_ctl" );  /* should not happen */
    }
}

static inline void remove_epoll_user( struct fd *fd, int user )
{
    if (epoll_fd == -1) return;

    if (pollfd[user].fd != -1)
    {
        struct epoll_event dummy;
        epoll_ctl( epoll_fd, EPOLL_CTL_DEL, fd->unix_fd, &dummy );
    }
}

static inline void main_loop_epoll(void)
{
    int i, ret, timeout;
    struct timespec ts;
    struct epoll_event events[128];
#ifdef HAVE_EPOLL_PWAIT2
    static int failed_epoll_pwait2 = 0;
#endif

    assert( POLLIN == EPOLLIN );
    assert( POLLOUT == EPOLLOUT );
    assert( POLLERR == EPOLLERR );
    assert( POLLHUP == EPOLLHUP );

    if (epoll_fd == -1) return;

    while (active_users)
    {
        timeout = get_next_timeout( &ts );

        if (!active_users) break;  /* last user removed by a timeout */
        if (epoll_fd == -1) break;  /* an error occurred with epoll */

#ifdef HAVE_EPOLL_PWAIT2
        if (!failed_epoll_pwait2)
        {
            ret = epoll_pwait2( epoll_fd, events, ARRAY_SIZE( events ), timeout == -1 ? NULL : &ts, NULL );
            if (ret == -1 && errno == ENOSYS)
                failed_epoll_pwait2 = 1;
        }
        if (failed_epoll_pwait2)
#endif
            ret = epoll_wait( epoll_fd, events, ARRAY_SIZE( events ), timeout );

        set_current_time();

        /* put the events into the pollfd array first, like poll does */
        for (i = 0; i < ret; i++)
        {
            int user = events[i].data.u32;
            pollfd[user].revents = events[i].events;
        }

        /* read events from the pollfd array, as set_fd_events may modify them */
        for (i = 0; i < ret; i++)
        {
            int user = events[i].data.u32;
            if (pollfd[user].revents) fd_poll_event( poll_users[user], pollfd[user].revents );
        }
    }
}

#elif defined(HAVE_KQUEUE)

static int kqueue_fd = -1;

static inline void init_epoll(void)
{
    kqueue_fd = kqueue();
}

static inline void set_fd_epoll_events( struct fd *fd, int user, int events )
{
    struct kevent ev[2];

    if (kqueue_fd == -1) return;

    EV_SET( &ev[0], fd->unix_fd, EVFILT_READ, 0, NOTE_LOWAT, 1, (void *)(long)user );
    EV_SET( &ev[1], fd->unix_fd, EVFILT_WRITE, 0, NOTE_LOWAT, 1, (void *)(long)user );

    if (events == -1)  /* stop waiting on this fd completely */
    {
        if (pollfd[user].fd == -1) return;  /* already removed */
        ev[0].flags |= EV_DELETE;
        ev[1].flags |= EV_DELETE;
    }
    else if (pollfd[user].fd == -1)
    {
        ev[0].flags |= EV_ADD | ((events & POLLIN) ? EV_ENABLE : EV_DISABLE);
        ev[1].flags |= EV_ADD | ((events & POLLOUT) ? EV_ENABLE : EV_DISABLE);
    }
    else
    {
        if (pollfd[user].events == events) return;  /* nothing to do */
        ev[0].flags |= (events & POLLIN) ? EV_ENABLE : EV_DISABLE;
        ev[1].flags |= (events & POLLOUT) ? EV_ENABLE : EV_DISABLE;
    }

    if (kevent( kqueue_fd, ev, 2, NULL, 0, NULL ) == -1)
    {
        if (errno == ENOMEM)  /* not enough memory, give up on kqueue */
        {
            close( kqueue_fd );
            kqueue_fd = -1;
        }
        else perror( "kevent" );  /* should not happen */
    }
}

static inline void remove_epoll_user( struct fd *fd, int user )
{
    if (kqueue_fd == -1) return;

    if (pollfd[user].fd != -1)
    {
        struct kevent ev[2];

        EV_SET( &ev[0], fd->unix_fd, EVFILT_READ, EV_DELETE, 0, 0, 0 );
        EV_SET( &ev[1], fd->unix_fd, EVFILT_WRITE, EV_DELETE, 0, 0, 0 );
        kevent( kqueue_fd, ev, 2, NULL, 0, NULL );
    }
}

static inline void main_loop_epoll(void)
{
    int i, ret, timeout;
    struct timespec ts;
    struct kevent events[128];

    if (kqueue_fd == -1) return;

    while (active_users)
    {
        timeout = get_next_timeout( &ts );

        if (!active_users) break;  /* last user removed by a timeout */
        if (kqueue_fd == -1) break;  /* an error occurred with kqueue */

        ret = kevent( kqueue_fd, NULL, 0, events, ARRAY_SIZE( events ), timeout == -1 ? NULL : &ts );

        set_current_time();

        /* put the events into the pollfd array first, like poll does */
        for (i = 0; i < ret; i++)
        {
            long user = (long)events[i].udata;
            pollfd[user].revents = 0;
        }
        for (i = 0; i < ret; i++)
        {
            long user = (long)events[i].udata;
            if (events[i].filter == EVFILT_READ) pollfd[user].revents |= POLLIN;
            else if (events[i].filter == EVFILT_WRITE) pollfd[user].revents |= POLLOUT;
            if (events[i].flags & EV_EOF) pollfd[user].revents |= POLLHUP;
            if (events[i].flags & EV_ERROR) pollfd[user].revents |= POLLERR;
        }

        /* read events from the pollfd array, as set_fd_events may modify them */
        for (i = 0; i < ret; i++)
        {
            long user = (long)events[i].udata;
            if (pollfd[user].revents) fd_poll_event( poll_users[user], pollfd[user].revents );
            pollfd[user].revents = 0;
        }
    }
}

#elif defined(USE_EVENT_PORTS)

static int port_fd = -1;

static inline void init_epoll(void)
{
    port_fd = port_create();
}

static inline void set_fd_epoll_events( struct fd *fd, int user, int events )
{
    int ret;

    if (port_fd == -1) return;

    if (events == -1)  /* stop waiting on this fd completely */
    {
        if (pollfd[user].fd == -1) return;  /* already removed */
        port_dissociate( port_fd, PORT_SOURCE_FD, fd->unix_fd );
    }
    else if (pollfd[user].fd == -1)
    {
        ret = port_associate( port_fd, PORT_SOURCE_FD, fd->unix_fd, events, (void *)user );
    }
    else
    {
        if (pollfd[user].events == events) return;  /* nothing to do */
        ret = port_associate( port_fd, PORT_SOURCE_FD, fd->unix_fd, events, (void *)user );
    }

    if (ret == -1)
    {
        if (errno == ENOMEM)  /* not enough memory, give up on port_associate */
        {
            close( port_fd );
            port_fd = -1;
        }
        else perror( "port_associate" );  /* should not happen */
    }
}

static inline void remove_epoll_user( struct fd *fd, int user )
{
    if (port_fd == -1) return;

    if (pollfd[user].fd != -1)
    {
        port_dissociate( port_fd, PORT_SOURCE_FD, fd->unix_fd );
    }
}

static inline void main_loop_epoll(void)
{
    int i, nget, ret, timeout;
    struct timespec ts;
    port_event_t events[128];

    if (port_fd == -1) return;

    while (active_users)
    {
        timeout = get_next_timeout( &ts );
        nget = 1;

        if (!active_users) break;  /* last user removed by a timeout */
        if (port_fd == -1) break;  /* an error occurred with event completion */

        ret = port_getn( port_fd, events, ARRAY_SIZE( events ), &nget, timeout == -1 ? NULL : &ts );

	if (ret == -1) break;  /* an error occurred with event completion */

        set_current_time();

        /* put the events into the pollfd array first, like poll does */
        for (i = 0; i < nget; i++)
        {
            long user = (long)events[i].portev_user;
            pollfd[user].revents = events[i].portev_events;
        }

        /* read events from the pollfd array, as set_fd_events may modify them */
        for (i = 0; i < nget; i++)
        {
            long user = (long)events[i].portev_user;
            if (pollfd[user].revents) fd_poll_event( poll_users[user], pollfd[user].revents );
            /* if we are still interested, reassociate the fd */
            if (pollfd[user].fd != -1) {
                port_associate( port_fd, PORT_SOURCE_FD, pollfd[user].fd, pollfd[user].events, (void *)user );
            }
        }
    }
}

#else /* HAVE_KQUEUE */

static inline void init_epoll(void) { }
static inline void set_fd_epoll_events( struct fd *fd, int user, int events ) { }
static inline void remove_epoll_user( struct fd *fd, int user ) { }
static inline void main_loop_epoll(void) { }

#endif /* USE_EPOLL */


/* add a user in the poll array and return its index, or -1 on failure */
static int add_poll_user( struct fd *fd )
{
    int ret;
    if (freelist)
    {
        ret = freelist - poll_users;
        freelist = (struct fd **)poll_users[ret];
    }
    else
    {
        if (nb_users == allocated_users)
        {
            struct fd **newusers;
            struct pollfd *newpoll;
            int new_count = allocated_users ? (allocated_users + allocated_users / 2) : 16;
            if (!(newusers = realloc( poll_users, new_count * sizeof(*poll_users) ))) return -1;
            if (!(newpoll = realloc( pollfd, new_count * sizeof(*pollfd) )))
            {
                if (allocated_users)
                    poll_users = newusers;
                else
                    free( newusers );
                return -1;
            }
            poll_users = newusers;
            pollfd = newpoll;
            if (!allocated_users) init_epoll();
            allocated_users = new_count;
        }
        ret = nb_users++;
    }
    pollfd[ret].fd = -1;
    pollfd[ret].events = 0;
    pollfd[ret].revents = 0;
    poll_users[ret] = fd;
    active_users++;
    return ret;
}

/* remove a user from the poll list */
static void remove_poll_user( struct fd *fd, int user )
{
    assert( user >= 0 );
    assert( poll_users[user] == fd );

    remove_epoll_user( fd, user );
    pollfd[user].fd = -1;
    pollfd[user].events = 0;
    pollfd[user].revents = 0;
    poll_users[user] = (struct fd *)freelist;
    freelist = &poll_users[user];
    active_users--;
}

/* process pending timeouts and return the time until the next timeout in milliseconds,
 * and full nanosecond precision in the timespec parameter if given */
static int get_next_timeout( struct timespec *ts )
{
    timeout_t ret = user_shared_data ? user_shared_data_timeout : -1;

    if (!list_empty( &abs_timeout_list ) || !list_empty( &rel_timeout_list ))
    {
        struct list expired_list, *ptr;

        /* first remove all expired timers from the list */

        list_init( &expired_list );
        while ((ptr = list_head( &abs_timeout_list )) != NULL)
        {
            struct timeout_user *timeout = LIST_ENTRY( ptr, struct timeout_user, entry );

            if (timeout->when <= current_time)
            {
                list_remove( &timeout->entry );
                list_add_tail( &expired_list, &timeout->entry );
            }
            else break;
        }
        while ((ptr = list_head( &rel_timeout_list )) != NULL)
        {
            struct timeout_user *timeout = LIST_ENTRY( ptr, struct timeout_user, entry );

            if (-timeout->when <= monotonic_time)
            {
                list_remove( &timeout->entry );
                list_add_tail( &expired_list, &timeout->entry );
            }
            else break;
        }

        /* now call the callback for all the removed timers */

        while ((ptr = list_head( &expired_list )) != NULL)
        {
            struct timeout_user *timeout = LIST_ENTRY( ptr, struct timeout_user, entry );
            list_remove( &timeout->entry );
            timeout->callback( timeout->private );
            free( timeout );
        }

        if ((ptr = list_head( &abs_timeout_list )) != NULL)
        {
            struct timeout_user *timeout = LIST_ENTRY( ptr, struct timeout_user, entry );
            timeout_t diff = timeout->when - current_time;
            if (diff < 0) diff = 0;
            if (ret == -1 || diff < ret) ret = diff;
        }

        if ((ptr = list_head( &rel_timeout_list )) != NULL)
        {
            struct timeout_user *timeout = LIST_ENTRY( ptr, struct timeout_user, entry );
            timeout_t diff = -timeout->when - monotonic_time;
            if (diff < 0) diff = 0;
            if (ret == -1 || diff < ret) ret = diff;
        }
    }

    /* infinite */
    if (ret == -1) return -1;

    if (ts)
    {
        ts->tv_sec = ret / TICKS_PER_SEC;
        ts->tv_nsec = (ret % TICKS_PER_SEC) * 100;
    }

    /* convert to milliseconds, ceil to avoid spinning with 0 timeout */
    ret = (ret + 9999) / 10000;
    if (ret > INT_MAX) ret = INT_MAX;
    return ret;
}

/* server main poll() loop */
void main_loop(void)
{
    int i, ret, timeout;

    set_current_time();
    server_start_time = current_time;

    main_loop_epoll();
    /* fall through to normal poll loop */

    while (active_users)
    {
        timeout = get_next_timeout( NULL );

        if (!active_users) break;  /* last user removed by a timeout */

        ret = poll( pollfd, nb_users, timeout );
        set_current_time();

        if (ret > 0)
        {
            for (i = 0; i < nb_users; i++)
            {
                if (pollfd[i].revents)
                {
                    fd_poll_event( poll_users[i], pollfd[i].revents );
                    if (!--ret) break;
                }
            }
        }
    }
}


/****************************************************************/
/* device functions */

static struct list device_hash[DEVICE_HASH_SIZE];

static int is_device_removable( dev_t dev, int unix_fd )
{
#if defined(linux) && defined(HAVE_FSTATFS)
    struct statfs stfs;

    /* check for floppy disk */
    if (major(dev) == FLOPPY_MAJOR) return 1;

    if (fstatfs( unix_fd, &stfs ) == -1) return 0;
    return (stfs.f_type == 0x9660 ||    /* iso9660 */
            stfs.f_type == 0x9fa1 ||    /* supermount */
            stfs.f_type == 0x15013346); /* udf */
#elif defined(__FreeBSD__) || defined(__FreeBSD_kernel__) || defined(__DragonFly__) || defined(__APPLE__)
    struct statfs stfs;

    if (fstatfs( unix_fd, &stfs ) == -1) return 0;
    return (!strcmp("cd9660", stfs.f_fstypename) || !strcmp("udf", stfs.f_fstypename));
#elif defined(__NetBSD__)
    struct statvfs stfs;

    if (fstatvfs( unix_fd, &stfs ) == -1) return 0;
    return (!strcmp("cd9660", stfs.f_fstypename) || !strcmp("udf", stfs.f_fstypename));
#elif defined(sun)
# include <sys/dkio.h>
# include <sys/vtoc.h>
    struct dk_cinfo dkinf;
    if (ioctl( unix_fd, DKIOCINFO, &dkinf ) == -1) return 0;
    return (dkinf.dki_ctype == DKC_CDROM ||
            dkinf.dki_ctype == DKC_NCRFLOPPY ||
            dkinf.dki_ctype == DKC_SMSFLOPPY ||
            dkinf.dki_ctype == DKC_INTEL82072 ||
            dkinf.dki_ctype == DKC_INTEL82077);
#else
    return 0;
#endif
}

/* retrieve the device object for a given fd, creating it if needed */
static struct device *get_device( dev_t dev, int unix_fd )
{
    struct device *device;
    unsigned int i, hash = dev % DEVICE_HASH_SIZE;

    if (device_hash[hash].next)
    {
        LIST_FOR_EACH_ENTRY( device, &device_hash[hash], struct device, entry )
            if (device->dev == dev) return (struct device *)grab_object( device );
    }
    else list_init( &device_hash[hash] );

    /* not found, create it */

    if (unix_fd == -1) return NULL;
    if ((device = alloc_object( &device_ops )))
    {
        device->dev = dev;
        device->removable = is_device_removable( dev, unix_fd );
        for (i = 0; i < INODE_HASH_SIZE; i++) list_init( &device->inode_hash[i] );
        list_add_head( &device_hash[hash], &device->entry );
    }
    return device;
}

static void device_dump( struct object *obj, int verbose )
{
    struct device *device = (struct device *)obj;
    fprintf( stderr, "Device dev=" );
    DUMP_LONG_LONG( device->dev );
    fprintf( stderr, "\n" );
}

static void device_destroy( struct object *obj )
{
    struct device *device = (struct device *)obj;
    unsigned int i;

    for (i = 0; i < INODE_HASH_SIZE; i++)
        assert( list_empty(&device->inode_hash[i]) );

    list_remove( &device->entry );  /* remove it from the hash table */
}

/****************************************************************/
/* inode functions */

/* A removal with POSIX semantics is of the name itself: of a link to a folder the link goes, whatever is in the folder. Without them the
 * name stands for the folder, which has to be empty. */
static int removes_link( const struct closed_fd *fd, unsigned int flags )
{
    struct stat st;

    return (flags & FILE_DISPOSITION_POSIX_SEMANTICS) && fd->unix_name && !sysrun_lstat( fd->unix_name, &st ) && S_ISLNK( st.st_mode );
}

static void unlink_closed_fd( struct inode *inode, struct closed_fd *fd )
{
    /* make sure it is still the same file; the check needs the same rights as the unlink (B28: in a directory only
     * the system group can search, the user's rights do not see the file and nothing was deleted) */
    struct stat st;
    int link = removes_link( fd, fd->disp_flags );

    /* only a file that an elevated program or one of session 0 opened */
    if ((fd->sysrun || session0_server) && sysrun_remove_closed( fd->unix_name, fd->sysrun, inode->device->dev, inode->ino, link )) return;
    if (!stat( fd->unix_name, &st ) && st.st_dev == inode->device->dev && st.st_ino == inode->ino)
    {
        if (S_ISDIR(st.st_mode) && !link) rmdir( fd->unix_name );
        else unlink( fd->unix_name );
    }
}

/* BXSRV-38: in session 0 a file that is removed by its name stays open until then. The name must still lead to this very inode, and
 * without an open descriptor its number could be another one's by now */
static int is_open_until_removed( const struct closed_fd *fd )
{
    return session0_server && (fd->disp_flags & FILE_DISPOSITION_DELETE);
}

/* WineExplorer BXSRV-30: whether the file can be removed from its folder when it is closed, which is too late to say no. Linux asks
 * for rights on the folder, not on the file. Session 0 has a way of its own (unlink_closed_fd). */
static int can_remove_file( const struct fd *fd )
{
    const char *name = fd->closed->unix_name, *slash;
    struct stat st_dir, st;
    char *dir;
    int ret;

    if (session0_server || !name || !(slash = strrchr( name, '/' ))) return 1;
    if (fd->closed->sysrun && sysrun_can_remove( name, fd->closed->sysrun )) return 1;
    if (!(dir = mem_alloc( slash - name + 2 ))) return 0;
    memcpy( dir, name, slash - name + 1 );
    dir[slash - name + 1] = 0;
    if (faccessat( AT_FDCWD, dir, W_OK | X_OK, AT_EACCESS )) ret = errno != EACCES && errno != EROFS;   /* moved meanwhile: nothing is known */
    else ret = !geteuid() || stat( dir, &st_dir ) || !(st_dir.st_mode & S_ISVTX) || st_dir.st_uid == geteuid() ||
               lstat( name, &st ) || st.st_uid == geteuid();   /* of a link, the link's owner */
    free( dir );
    return ret;
}

/* close all pending file descriptors in the closed list */
static void inode_close_pending( struct inode *inode, int keep_unlinks )
{
    struct list *ptr = list_head( &inode->closed );

    while (ptr)
    {
        struct closed_fd *fd = LIST_ENTRY( ptr, struct closed_fd, entry );
        struct list *next = list_next( &inode->closed, ptr );

        if (fd->unix_fd != -1 && !(keep_unlinks && is_open_until_removed( fd )))
        {
            close( fd->unix_fd );
            fd->unix_fd = -1;
        }

        /* get rid of it unless there's an unlink pending on that file */
        if (!keep_unlinks || !(fd->disp_flags & FILE_DISPOSITION_DELETE))
        {
            list_remove( ptr );
            free( fd->unix_name );
            free( fd );
        }
        ptr = next;
    }
}

static void inode_dump( struct object *obj, int verbose )
{
    struct inode *inode = (struct inode *)obj;
    fprintf( stderr, "Inode device=%p ino=", inode->device );
    DUMP_LONG_LONG( inode->ino );
    fprintf( stderr, "\n" );
}

static void inode_destroy( struct object *obj )
{
    struct inode *inode = (struct inode *)obj;
    struct list *ptr;

    assert( list_empty(&inode->open) );
    assert( list_empty(&inode->locks) );

    list_remove( &inode->entry );

    while ((ptr = list_head( &inode->closed )))
    {
        struct closed_fd *fd = LIST_ENTRY( ptr, struct closed_fd, entry );
        list_remove( ptr );
        if (fd->unix_fd != -1 && !is_open_until_removed( fd ))
        {
            close( fd->unix_fd );
            fd->unix_fd = -1;
        }
        if (fd->disp_flags & FILE_DISPOSITION_DELETE)
            unlink_closed_fd( inode, fd );
        if (fd->unix_fd != -1) close( fd->unix_fd );
        free( fd->unix_name );
        free( fd );
    }
    release_object( inode->device );
}

/* retrieve the inode object for a given fd, creating it if needed */
static struct inode *get_inode( dev_t dev, ino_t ino, int unix_fd )
{
    struct device *device;
    struct inode *inode;
    unsigned int hash = ino % INODE_HASH_SIZE;

    if (!(device = get_device( dev, unix_fd ))) return NULL;

    LIST_FOR_EACH_ENTRY( inode, &device->inode_hash[hash], struct inode, entry )
    {
        if (inode->ino == ino)
        {
            release_object( device );
            return (struct inode *)grab_object( inode );
        }
    }

    /* not found, create it */
    if ((inode = alloc_object( &inode_ops )))
    {
        inode->device = device;
        inode->ino    = ino;
        list_init( &inode->open );
        list_init( &inode->locks );
        list_init( &inode->closed );
        list_add_head( &device->inode_hash[hash], &inode->entry );
    }
    else release_object( device );

    return inode;
}

/* S14 security pins for replaced hives may be retired only after every server
 * file/mapping/lock reference is gone. A raw Unix descriptor held by the
 * security manager does not create an inode object. Never create one here. */
int e1s_profile_inode_busy( dev_t dev, ino_t ino )
{
    struct device *device = get_device( dev, -1 );
    struct inode *inode;
    int busy = 0;
    if (device)
    {
        LIST_FOR_EACH_ENTRY( inode, &device->inode_hash[ino % INODE_HASH_SIZE], struct inode, entry )
            if (inode->ino == ino) { busy = 1; break; }
        release_object( device );
    }
    if (busy) return 1;
#if defined(WEX_E1S13_HKU_TEST) && defined(__linux__)
    {
        struct fd *fd;
        struct stat st;
        /* Imported descriptors have no inode object. Include them before
         * retiring security state; an indeterminate fstat retains the pin. */
        LIST_FOR_EACH_ENTRY( fd, &e1s_profile_fds, struct fd, e1s_profile_entry )
            if (!fd->inode && fd->unix_fd >= 0)
            {
                if (fstat( fd->unix_fd, &st )) return 1;
                if (st.st_dev == dev && st.st_ino == ino) return 1;
            }
    }
    return 0;
#else
    return 1; /* absence of the complete lab inventory is not a negative proof */
#endif
}

static int inode_has_pending_close( struct inode *inode, const char *path )
{
    struct closed_fd *fd;

    LIST_FOR_EACH_ENTRY( fd, &inode->closed, struct closed_fd, entry )
        if (!strcmp( fd->unix_name, path )) return 1;
    return 0;
}

/* add fd to the inode list of file descriptors to close */
static void inode_add_closed_fd( struct inode *inode, struct closed_fd *fd )
{
    /* a file without a name (its path is too long, or it was removed right after the open) cannot be removed by one */
    if (!fd->unix_name) fd->disp_flags &= ~FILE_DISPOSITION_DELETE;

    if (!list_empty( &inode->locks ))
    {
        list_add_head( &inode->closed, &fd->entry );
    }
    else if ((fd->disp_flags & FILE_DISPOSITION_DELETE) &&
        (fd->disp_flags & FILE_DISPOSITION_POSIX_SEMANTICS))
    {
        /* close the fd and unlink it at once */
        if (fd->unix_fd != -1 && !is_open_until_removed( fd ))
        {
            close( fd->unix_fd );
            fd->unix_fd = -1;
        }
        unlink_closed_fd( inode, fd );
        if (fd->unix_fd != -1) close( fd->unix_fd );
        free( fd->unix_name );
        free( fd );
    }
    else if ((fd->disp_flags & FILE_DISPOSITION_DELETE) && !inode_has_pending_close( inode, fd->unix_name ))
    {
        /* close the fd but keep the structure around for unlink */
        if (fd->unix_fd != -1 && !is_open_until_removed( fd ))
        {
            close( fd->unix_fd );
            fd->unix_fd = -1;
        }
        list_add_head( &inode->closed, &fd->entry );
    }
    else  /* no locks on this inode and no unlink, get rid of the fd */
    {
        if (fd->unix_fd != -1) close( fd->unix_fd );
        free( fd->unix_name );
        free( fd );
    }
}


/****************************************************************/
/* file lock functions */

static void file_lock_dump( struct object *obj, int verbose )
{
    struct file_lock *lock = (struct file_lock *)obj;
    fprintf( stderr, "Lock %s fd=%p proc=%p start=",
             lock->shared ? "shared" : "excl", lock->fd, lock->process );
    DUMP_LONG_LONG( lock->start );
    fprintf( stderr, " end=" );
    DUMP_LONG_LONG( lock->end );
    fprintf( stderr, "\n" );
}

static struct object *file_lock_get_sync( struct object *obj )
{
    struct file_lock *lock = (struct file_lock *)obj;
    assert( obj->ops == &file_lock_ops );
    return grab_object( lock->sync );
}

static void file_lock_destroy( struct object *obj )
{
    struct file_lock *lock = (struct file_lock *)obj;
    assert( obj->ops == &file_lock_ops );
    if (lock->sync) release_object( lock->sync );
}

/* set (or remove) a Unix lock if possible for the given range */
static int set_unix_lock( struct fd *fd, file_pos_t start, file_pos_t end, int type )
{
    struct flock fl;

    if (!fd->fs_locks) return 1;  /* no fs locks possible for this fd */
    for (;;)
    {
        if (start == end) return 1;  /* can't set zero-byte lock */
        if (start > max_unix_offset) return 1;  /* ignore it */
        fl.l_type   = type;
        fl.l_whence = SEEK_SET;
        fl.l_start  = start;
        if (!end || end > max_unix_offset) fl.l_len = 0;
        else fl.l_len = end - start;
        if (fcntl( fd->unix_fd, F_SETLK, &fl ) != -1) return 1;

        switch(errno)
        {
        case EACCES:
            /* check whether locks work at all on this file system */
            if (fcntl( fd->unix_fd, F_GETLK, &fl ) != -1)
            {
                set_error( STATUS_FILE_LOCK_CONFLICT );
                return 0;
            }
            /* fall through */
        case EIO:
        case ENOLCK:
        case ENOTSUP:
            /* no locking on this fs, just ignore it */
            fd->fs_locks = 0;
            return 1;
        case EAGAIN:
            set_error( STATUS_FILE_LOCK_CONFLICT );
            return 0;
        case EBADF:
            /* this can happen if we try to set a write lock on a read-only file */
            /* try to at least grab a read lock */
            if (fl.l_type == F_WRLCK)
            {
                type = F_RDLCK;
                break; /* retry */
            }
            set_error( STATUS_ACCESS_DENIED );
            return 0;
#ifdef EOVERFLOW
        case EOVERFLOW:
#endif
        case EINVAL:
            /* this can happen if off_t is 64-bit but the kernel only supports 32-bit */
            /* in that case we shrink the limit and retry */
            if (max_unix_offset > INT_MAX)
            {
                max_unix_offset = INT_MAX;
                break;  /* retry */
            }
            /* fall through */
        default:
            file_set_error();
            return 0;
        }
    }
}

/* check if interval [start;end) overlaps the lock */
static inline int lock_overlaps( struct file_lock *lock, file_pos_t start, file_pos_t end )
{
    if (lock->end && start >= lock->end) return 0;
    if (end && lock->start >= end) return 0;
    return 1;
}

/* remove Unix locks for all bytes in the specified area that are no longer locked */
static void remove_unix_locks( struct fd *fd, file_pos_t start, file_pos_t end )
{
    struct hole
    {
        struct hole *next;
        struct hole *prev;
        file_pos_t   start;
        file_pos_t   end;
    } *first, *cur, *next, *buffer;

    struct file_lock *lock;
    int count = 0;

    if (!fd->inode) return;
    if (!fd->fs_locks) return;
    if (start == end || start > max_unix_offset) return;
    if (!end || end > max_unix_offset) end = max_unix_offset + 1;

    /* count the number of locks overlapping the specified area */

    LIST_FOR_EACH_ENTRY( lock, &fd->inode->locks, struct file_lock, inode_entry )
    {
        if (lock->start == lock->end) continue;
        if (lock_overlaps( lock, start, end )) count++;
    }

    if (!count)  /* no locks at all, we can unlock everything */
    {
        set_unix_lock( fd, start, end, F_UNLCK );
        return;
    }

    /* allocate space for the list of holes */
    /* max. number of holes is number of locks + 1 */

    if (!(buffer = malloc( sizeof(*buffer) * (count+1) ))) return;
    first = buffer;
    first->next  = NULL;
    first->prev  = NULL;
    first->start = start;
    first->end   = end;
    next = first + 1;

    /* build a sorted list of unlocked holes in the specified area */

    LIST_FOR_EACH_ENTRY( lock, &fd->inode->locks, struct file_lock, inode_entry )
    {
        if (lock->start == lock->end) continue;
        if (!lock_overlaps( lock, start, end )) continue;

        /* go through all the holes touched by this lock */
        for (cur = first; cur; cur = cur->next)
        {
            if (cur->end <= lock->start) continue; /* hole is before start of lock */
            if (lock->end && cur->start >= lock->end) break;  /* hole is after end of lock */

            /* now we know that lock is overlapping hole */

            if (cur->start >= lock->start)  /* lock starts before hole, shrink from start */
            {
                cur->start = lock->end;
                if (cur->start && cur->start < cur->end) break;  /* done with this lock */
                /* now hole is empty, remove it */
                if (cur->next) cur->next->prev = cur->prev;
                if (cur->prev) cur->prev->next = cur->next;
                else if (!(first = cur->next)) goto done;  /* no more holes at all */
            }
            else if (!lock->end || cur->end <= lock->end)  /* lock larger than hole, shrink from end */
            {
                cur->end = lock->start;
                assert( cur->start < cur->end );
            }
            else  /* lock is in the middle of hole, split hole in two */
            {
                next->prev = cur;
                next->next = cur->next;
                cur->next = next;
                next->start = lock->end;
                next->end = cur->end;
                cur->end = lock->start;
                assert( next->start < next->end );
                assert( cur->end < next->start );
                next++;
                break;  /* done with this lock */
            }
        }
    }

    /* clear Unix locks for all the holes */

    for (cur = first; cur; cur = cur->next)
        set_unix_lock( fd, cur->start, cur->end, F_UNLCK );

 done:
    free( buffer );
}

/* create a new lock on a fd */
static struct file_lock *add_lock( struct fd *fd, int shared, file_pos_t start, file_pos_t end )
{
    struct file_lock *lock;

    if (!(lock = alloc_object( &file_lock_ops ))) return NULL;
    lock->sync    = NULL;
    lock->shared  = shared;
    lock->start   = start;
    lock->end     = end;
    lock->fd      = fd;
    lock->process = current->process;

    if (!(lock->sync = create_internal_sync( 1, 0 ))) goto error;
    /* now try to set a Unix lock */
    if (!set_unix_lock( lock->fd, lock->start, lock->end, lock->shared ? F_RDLCK : F_WRLCK )) goto error;
    list_add_tail( &fd->locks, &lock->fd_entry );
    list_add_tail( &fd->inode->locks, &lock->inode_entry );
    list_add_tail( &lock->process->locks, &lock->proc_entry );
    return lock;

error:
    release_object( lock );
    return NULL;
}

/* remove an existing lock */
static void remove_lock( struct file_lock *lock, int remove_unix )
{
    struct inode *inode = lock->fd->inode;

    list_remove( &lock->fd_entry );
    list_remove( &lock->inode_entry );
    list_remove( &lock->proc_entry );
    if (remove_unix) remove_unix_locks( lock->fd, lock->start, lock->end );
    if (list_empty( &inode->locks )) inode_close_pending( inode, 1 );
    lock->process = NULL;
    signal_sync( lock->sync );
    release_object( lock );
}

/* remove all locks owned by a given process */
void remove_process_locks( struct process *process )
{
    struct list *ptr;

    while ((ptr = list_head( &process->locks )))
    {
        struct file_lock *lock = LIST_ENTRY( ptr, struct file_lock, proc_entry );
        remove_lock( lock, 1 );  /* this removes it from the list */
    }
}

/* remove all locks on a given fd */
static void remove_fd_locks( struct fd *fd )
{
    file_pos_t start = FILE_POS_T_MAX, end = 0;
    struct list *ptr;

    while ((ptr = list_head( &fd->locks )))
    {
        struct file_lock *lock = LIST_ENTRY( ptr, struct file_lock, fd_entry );
        if (lock->start < start) start = lock->start;
        if (!lock->end || lock->end > end) end = lock->end - 1;
        remove_lock( lock, 0 );
    }
    if (start < end) remove_unix_locks( fd, start, end + 1 );
}

/* add a lock on an fd */
/* returns handle to wait on */
obj_handle_t lock_fd( struct fd *fd, file_pos_t start, file_pos_t count, int shared, int wait )
{
    struct file_lock *lock;
    file_pos_t end = start + count;

    if (!fd->inode)  /* not a regular file */
    {
        set_error( STATUS_INVALID_DEVICE_REQUEST );
        return 0;
    }

    /* don't allow wrapping locks */
    if (end && end < start)
    {
        set_error( STATUS_INVALID_PARAMETER );
        return 0;
    }

    /* check if another lock on that file overlaps the area */
    LIST_FOR_EACH_ENTRY( lock, &fd->inode->locks, struct file_lock, inode_entry )
    {
        if (!lock_overlaps( lock, start, end )) continue;
        if (shared && (lock->shared || lock->fd == fd)) continue;
        /* found one */
        if (!wait)
        {
            set_error( STATUS_FILE_LOCK_CONFLICT );
            return 0;
        }
        set_error( STATUS_PENDING );
        return alloc_handle_no_access_check( current->process, lock, SYNCHRONIZE, 0 );  /* B430 (create_request_async) */
    }

    /* not found, add it */
    if (add_lock( fd, shared, start, end )) return 0;
    if (get_error() == STATUS_FILE_LOCK_CONFLICT)
    {
        /* Unix lock conflict -> tell client to wait and retry */
        if (wait) set_error( STATUS_PENDING );
    }
    return 0;
}

/* remove a lock on an fd */
void unlock_fd( struct fd *fd, file_pos_t start, file_pos_t count )
{
    struct file_lock *lock;
    file_pos_t end = start + count;

    /* find an existing lock with the exact same parameters */
    LIST_FOR_EACH_ENTRY( lock, &fd->locks, struct file_lock, fd_entry )
    {
        if ((lock->start == start) && (lock->end == end))
        {
            remove_lock( lock, 1 );
            return;
        }
    }
    set_error( STATUS_RANGE_NOT_LOCKED );
}


/****************************************************************/
/* file descriptor functions */

static void fd_dump( struct object *obj, int verbose )
{
    struct fd *fd = (struct fd *)obj;
    fprintf( stderr, "Fd unix_fd=%d user=%p options=%08x", fd->unix_fd, fd->user, fd->options );
    if (fd->inode) fprintf( stderr, " inode=%p disp_flags=%x", fd->inode, fd->closed->disp_flags );
    fprintf( stderr, "\n" );
}

static struct object *fd_get_sync( struct object *obj )
{
    struct fd *fd = (struct fd *)obj;
    return grab_object( fd->sync );
}

static void fd_destroy( struct object *obj )
{
    struct fd *fd = (struct fd *)obj;
#if defined(WEX_E1S13_HKU_TEST) && defined(__linux__)
    list_remove( &fd->e1s_profile_entry );
#endif

    free_async_queue( &fd->read_q );
    free_async_queue( &fd->write_q );
    free_async_queue( &fd->wait_q );

    if (fd->map_addr) free_map_addr( fd->map_addr, fd->map_size );
    if (fd->completion) release_object( fd->completion );
    remove_fd_locks( fd );
    list_remove( &fd->inode_entry );
    if (fd->poll_index != -1) remove_poll_user( fd, fd->poll_index );
    free( fd->nt_name );
    if (fd->inode)
    {
        inode_add_closed_fd( fd->inode, fd->closed );
        release_object( fd->inode );
    }
    else  /* no inode, close it right away */
    {
        if (fd->unix_fd != -1) close( fd->unix_fd );
        free( fd->unix_name );
    }
    if (fd->sync) release_object( fd->sync );
}

static inline bool is_replace_file_disposition( unsigned int disposition )
{
    return (disposition == FILE_SUPERSEDE ||
            disposition == FILE_OVERWRITE ||
            disposition == FILE_OVERWRITE_IF);
}

/* check if the desired access is possible without violating */
/* the sharing mode of other opens of the same file */
static unsigned int check_sharing( struct fd *fd, unsigned int access, unsigned int sharing,
                                   unsigned int disposition, unsigned int options )
{
    /* only a few access bits are meaningful wrt sharing */
    const unsigned int read_access = FILE_READ_DATA | FILE_EXECUTE;
    const unsigned int write_access = FILE_WRITE_DATA | FILE_APPEND_DATA;
    const unsigned int all_access = read_access | write_access | DELETE;

    unsigned int existing_sharing = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    unsigned int existing_access = 0;
    struct fd *fd_ptr;

    fd->access = access;
    fd->sharing = sharing;

    LIST_FOR_EACH_ENTRY( fd_ptr, &fd->inode->open, struct fd, inode_entry )
    {
        if (fd_ptr == fd) continue;
        /* if access mode is 0, sharing mode is ignored */
        if (fd_ptr->access & all_access) existing_sharing &= fd_ptr->sharing;
        existing_access |= fd_ptr->access;
    }

    if (((access & read_access) && !(existing_sharing & FILE_SHARE_READ)) ||
        ((access & write_access) && !(existing_sharing & FILE_SHARE_WRITE)) ||
        ((access & DELETE) && !(existing_sharing & FILE_SHARE_DELETE)))
        return STATUS_SHARING_VIOLATION;
    if (((existing_access & FILE_MAPPING_WRITE) && !(sharing & FILE_SHARE_WRITE)) ||
        ((existing_access & FILE_MAPPING_IMAGE) && (access & FILE_WRITE_DATA)))
        return STATUS_SHARING_VIOLATION;
    if ((existing_access & FILE_MAPPING_IMAGE) && (options & FILE_DELETE_ON_CLOSE))
        return STATUS_CANNOT_DELETE;
    if ((existing_access & FILE_MAPPING_ACCESS) && is_replace_file_disposition( disposition ))
        return STATUS_USER_MAPPED_FILE;
    if (!(access & all_access))
        return 0;  /* if access mode is 0, sharing mode is ignored (except for mappings) */
    if (((existing_access & read_access) && !(sharing & FILE_SHARE_READ)) ||
        ((existing_access & write_access) && !(sharing & FILE_SHARE_WRITE)) ||
        ((existing_access & DELETE) && !(sharing & FILE_SHARE_DELETE)))
        return STATUS_SHARING_VIOLATION;
    return 0;
}

/* set the events that select waits for on this fd */
void set_fd_events( struct fd *fd, int events )
{
    int user = fd->poll_index;
    assert( poll_users[user] == fd );

    set_fd_epoll_events( fd, user, events );

    if (events == -1)  /* stop waiting on this fd completely */
    {
        pollfd[user].fd = -1;
        pollfd[user].events = POLLERR;
        pollfd[user].revents = 0;
    }
    else
    {
        pollfd[user].fd = fd->unix_fd;
        pollfd[user].events = events;
    }
}

/* get the events we want to poll() for */
static int get_poll_events( struct fd *fd )
{
    if (fd->fd_ops->get_poll_events) return fd->fd_ops->get_poll_events( fd );
    return default_fd_get_poll_events( fd );
}

/* prepare an fd for unmounting its corresponding device */
static inline void unmount_fd( struct fd *fd )
{
    assert( fd->inode );

    async_wake_up( &fd->read_q, STATUS_VOLUME_DISMOUNTED );
    async_wake_up( &fd->write_q, STATUS_VOLUME_DISMOUNTED );

    if (fd->poll_index != -1) set_fd_events( fd, -1 );

    if (fd->unix_fd != -1) close( fd->unix_fd );

    fd->unix_fd = -1;
    fd->no_fd_status = STATUS_VOLUME_DISMOUNTED;
    fd->closed->unix_fd = -1;
    fd->closed->disp_flags = 0;

    /* stop using Unix locks on this fd (existing locks have been removed by close) */
    fd->fs_locks = 0;
}

/* allocate an fd object, without setting the unix fd yet */
static struct fd *alloc_fd_object(void)
{
    struct fd *fd = alloc_object( &fd_ops );

    if (!fd) return NULL;

    fd->fd_ops     = NULL;
    fd->sync       = NULL;
    fd->user       = NULL;
    fd->inode      = NULL;
    fd->closed     = NULL;
    fd->map_addr   = 0;
    fd->map_size   = 0;
    fd->access     = 0;
    fd->options    = 0;
    fd->sharing    = 0;
    fd->owner_limit = 0;
    fd->confined_access = 0;
    fd->unix_fd    = -1;
    fd->unix_name  = NULL;
    fd->nt_name    = NULL;
    fd->nt_namelen = 0;
    fd->cacheable  = 0;
    fd->fs_locks   = 1;
    fd->poll_index = -1;
    fd->completion = NULL;
    fd->comp_flags = 0;
    init_async_queue( &fd->read_q );
    init_async_queue( &fd->write_q );
    init_async_queue( &fd->wait_q );
    list_init( &fd->inode_entry );
    list_init( &fd->locks );
#if defined(WEX_E1S13_HKU_TEST) && defined(__linux__)
    list_init( &fd->e1s_profile_entry );
    list_add_tail( &e1s_profile_fds, &fd->e1s_profile_entry );
#endif

    if (!(fd->sync = create_internal_sync( 1, 1 ))) goto error;
    if ((fd->poll_index = add_poll_user( fd )) == -1) goto error;

    return fd;

error:
    release_object( fd );
    return NULL;
}

/* allocate a pseudo fd object, for objects that need to behave like files but don't have a unix fd */
struct fd *alloc_pseudo_fd( const struct fd_ops *fd_user_ops, struct object *user, unsigned int options )
{
    struct fd *fd = alloc_object( &fd_ops );

    if (!fd) return NULL;

    fd->fd_ops     = fd_user_ops;
    fd->sync       = NULL;
    fd->user       = user;
    fd->inode      = NULL;
    fd->closed     = NULL;
    fd->map_addr   = 0;
    fd->map_size   = 0;
    fd->access     = 0;
    fd->options    = options;
    fd->sharing    = 0;
    fd->owner_limit = 0;
    fd->confined_access = 0;
    fd->unix_name  = NULL;
    fd->nt_name    = NULL;
    fd->nt_namelen = 0;
    fd->unix_fd    = -1;
    fd->cacheable  = 0;
    fd->fs_locks   = 0;
    fd->poll_index = -1;
    fd->completion = NULL;
    fd->comp_flags = 0;
    fd->no_fd_status = STATUS_BAD_DEVICE_TYPE;
    init_async_queue( &fd->read_q );
    init_async_queue( &fd->write_q );
    init_async_queue( &fd->wait_q );
    list_init( &fd->inode_entry );
    list_init( &fd->locks );
#if defined(WEX_E1S13_HKU_TEST) && defined(__linux__)
    list_init( &fd->e1s_profile_entry );
    list_add_tail( &e1s_profile_fds, &fd->e1s_profile_entry );
#endif

    if (!(fd->sync = create_internal_sync( 1, 1 )))
    {
        release_object( fd );
        return NULL;
    }
    return fd;
}

/* duplicate an fd object for a different user */
struct fd *dup_fd_object( struct fd *orig, unsigned int access, unsigned int sharing, unsigned int options )
{
    unsigned int err;
    struct fd *fd = alloc_fd_object();

    if (!fd) return NULL;

    fd->options    = options;
    fd->cacheable  = orig->cacheable;
    fd->owner_limit = orig->owner_limit;

    if (orig->unix_name)
    {
        if (!(fd->unix_name = mem_alloc( strlen(orig->unix_name) + 1 ))) goto failed;
        strcpy( fd->unix_name, orig->unix_name );
    }
    if (orig->nt_namelen)
    {
        if (!(fd->nt_name = memdup( orig->nt_name, orig->nt_namelen ))) goto failed;
        fd->nt_namelen = orig->nt_namelen;
    }

    if (orig->inode)
    {
        struct closed_fd *closed = mem_alloc( sizeof(*closed) );
        if (!closed) goto failed;
        if ((fd->unix_fd = dup( orig->unix_fd )) == -1)
        {
            file_set_error();
            free( closed );
            goto failed;
        }
        closed->unix_fd = fd->unix_fd;
        closed->disp_flags = 0;
        closed->sysrun = orig->closed ? orig->closed->sysrun : 0;
        sysrun_note_fd( fd->unix_fd, sysrun_get_fd_note( orig->unix_fd ) );
        closed->unix_name = fd->unix_name;
        fd->closed = closed;
        fd->inode = (struct inode *)grab_object( orig->inode );
        list_add_head( &fd->inode->open, &fd->inode_entry );
        if ((err = check_sharing( fd, access, sharing, FILE_OPEN, options )))
        {
            set_error( err );
            goto failed;
        }
    }
    else if ((fd->unix_fd = dup( orig->unix_fd )) == -1)
    {
        file_set_error();
        goto failed;
    }
    else sysrun_note_fd( fd->unix_fd, 0 );
    return fd;

failed:
    release_object( fd );
    return NULL;
}

/* find an existing fd object that can be reused for a mapping */
struct fd *get_fd_object_for_mapping( struct fd *fd, unsigned int access, unsigned int sharing )
{
    struct fd *fd_ptr;

    if (!fd->inode) return NULL;

    LIST_FOR_EACH_ENTRY( fd_ptr, &fd->inode->open, struct fd, inode_entry )
        if (fd_ptr->access == access && fd_ptr->sharing == sharing)
            return (struct fd *)grab_object( fd_ptr );

    return NULL;
}

/* sets the user of an fd that previously had no user */
void set_fd_user( struct fd *fd, const struct fd_ops *user_ops, struct object *user )
{
    assert( fd->fd_ops == NULL );
    fd->fd_ops = user_ops;
    fd->user   = user;
}

char *dup_fd_name( struct fd *root, const char *name )
{
    char *ret;

    if (!root) return strdup( name );
    if (!root->unix_name) return NULL;

    /* skip . prefix */
    if (name[0] == '.' && (!name[1] || name[1] == '/')) name++;

    if ((ret = malloc( strlen(root->unix_name) + strlen(name) + 2 )))
    {
        strcpy( ret, root->unix_name );
        if (name[0] && name[0] != '/') strcat( ret, "/" );
        strcat( ret, name );
    }
    return ret;
}

static WCHAR *dup_nt_name( struct fd *root, struct unicode_str name, data_size_t *len )
{
    WCHAR *ptr, *ret;

    if (!root)
    {
        *len = name.len;
        if (!name.len) return NULL;
        return memdup( name.str, name.len );
    }
    if (!root->nt_namelen) return NULL;

    /* skip . prefix */
    if (name.len && name.str[0] == '.' && (name.len == sizeof(WCHAR) || name.str[1] == '\\'))
    {
        name.str++;
        name.len -= sizeof(WCHAR);
    }
    if ((ret = malloc( root->nt_namelen + name.len + sizeof(WCHAR) )))
    {
        ptr = mem_append( ret, root->nt_name, root->nt_namelen );
        if (name.len && name.str[0] != '\\' && ptr[-1] != '\\') *ptr++ = '\\';
        ptr = mem_append( ptr, name.str, name.len );
        *len = (ptr - ret) * sizeof(WCHAR);
    }
    return ret;
}

struct unicode_str get_nt_name( struct fd *fd )
{
    struct unicode_str name = { .str = fd->nt_name, .len = fd->nt_namelen };
    return name;
}

/* WineExplorer BXSRV-4: a directory made with a descriptor that does not let its owner read it (an empty DACL) could not be
 * opened by its own create, which then failed and left it behind. It is made with the owner's read bit, which this takes
 * away once it is open, starting from the mode it got (umask, setgid). mode is the one wanted. When that fails, the new
 * directory is removed, so that a failed create leaves nothing. */
static int open_new_locked_dir( const char *name, mode_t mode )
{
    struct stat st;
    int err, fd = sysrun_open( name, O_RDONLY | O_NONBLOCK | O_DIRECTORY | O_NOFOLLOW, 0 );

    if (fd != -1 && !fstat( fd, &st ))
    {
        /* bits nobody asked for: a file system without Unix modes (FAT, a Windows drive), where the directory can be opened */
        if (st.st_mode & 0777 & ~(mode | S_IRUSR)) return fd;
        if (st.st_uid != getuid() && !sysrun_owns_for_current( &st ))  /* not the one just made: left alone */
        {
            close( fd );
            errno = EACCES;
            return -1;
        }
        if (!sysrun_fchmod( fd, st.st_mode & 07777 & ~S_IRUSR )) return fd;
    }
    err = errno;
    if (fd != -1) close( fd );
    sysrun_rmdir( name );
    errno = err;
    return -1;
}

static int open_file_or_dir( const char *name, unsigned int access, int flags, mode_t mode )
{
    int fd, rw_mode = O_RDONLY;

    if (access & (FILE_WRITE_DATA | FILE_APPEND_DATA))
        rw_mode = (access & FILE_READ_DATA) ? O_RDWR : O_WRONLY;

    fd = sysrun_open( name, rw_mode | flags | O_NONBLOCK, mode );

    /* if we tried to open a directory for write access, retry read-only */
    if (fd == -1 && errno == EISDIR && (rw_mode != O_RDONLY || (flags & O_CREAT)))
        fd = sysrun_open( name, O_RDONLY | O_NONBLOCK, mode );

    return fd;
}

static int dir_is_readonly( int unix_fd );

/* WineExplorer B300, BXSRV-3: whether path_fd_name leads to the file opened as fd (with O_PATH) and to no other, also after a
 * rename. Without it nothing may be read or changed by that path. st is the file's, from fstat */
int path_fd_is_safe( int fd, const struct stat *st )
{
#if defined(O_PATH) && defined(__linux__)
    /* local file systems on which /proc/self/fd/N stays with the opened inode. 9p (DrvFs) was measured not to; FUSE,
     * CIFS and the like may not either */
    static const unsigned int file_systems[] =
    {
        0xef53,      /* ext2, ext3, ext4 */
        0x9123683e,  /* btrfs */
        0x58465342,  /* XFS */
        0xf2f52010,  /* F2FS */
        0x01021994,  /* tmpfs */
        0x794c7630,  /* overlayfs */
        0x2fc12fc1,  /* ZFS */
        0xca451a4e,  /* bcachefs */
    };
    struct stat st_path;
    struct statfs fs;
    char path[32];
    unsigned int i;

    if (fstatfs( fd, &fs )) return 0;
    for (i = 0; i < ARRAY_SIZE(file_systems); i++) if (file_systems[i] == (unsigned int)fs.f_type) break;
    if (i == ARRAY_SIZE(file_systems)) return 0;
    /* it needs /proc */
    return path_fd_name( fd, path ) && !stat( path, &st_path ) &&
           st_path.st_dev == st->st_dev && st_path.st_ino == st->st_ino;
#else
    return 0;
#endif
}

/* WineExplorer B300 (docs/OWNER_RIGHTS_FILES.md): the owner of a file may always read and set its descriptor, as on
 * Windows, but the Unix mode made from an empty or deny-all DACL does not even let it open the file. After such a failed
 * open, one for nothing but those rights gets an O_PATH descriptor: it needs no permission on the file, changes nothing
 * and can neither read nor write data. *limit is what the object, and so every handle to it, is limited to: the rights
 * asked for, because on Windows a duplicate of a file handle never gets more, not even what its owner could open the file
 * for. Returns -1 with the first open's EACCES when this route does not apply. */
static int open_for_owner( const char *name, unsigned int access, unsigned int disposition, unsigned int *limit )
{
#if defined(O_PATH) && defined(__linux__)
    const unsigned int named = access & ~MAXIMUM_ALLOWED;
    unsigned int rights;
    struct stat st;
    int fd;

    if (disposition != FILE_OPEN && disposition != FILE_OPEN_IF) goto failed;
    if (!access || (named & ~(READ_CONTROL | WRITE_DAC))) goto failed;
    if ((fd = sysrun_open( name, O_PATH, 0 )) == -1) goto failed;
    if (fstat( fd, &st ) || (st.st_uid != getuid() && !sysrun_owns_for_current( &st )) || (!S_ISREG( st.st_mode ) && !S_ISDIR( st.st_mode ))) goto close;
    if (!path_fd_is_safe( fd, &st )) goto close;  /* the descriptor could be neither read nor set later */

    rights = file_owner_rights( fd, &st );
    if (rights && !(named & ~rights))
    {
        *limit = (access & MAXIMUM_ALLOWED) ? rights : named;
        return fd;
    }
close:
    close( fd );
failed:
#endif
    errno = EACCES;
    return -1;
}

unsigned int fd_owner_limit( struct fd *fd )
{
    return fd->owner_limit;
}

/* B369: what open_fd granted a confined token, including what the folder added (DELETE, FILE_READ_ATTRIBUTES) and all
 * that was asked for on an entry this open made; create_file gives the first handle that. MAXIMUM_ALLOWED marks a confined
 * open (the rights may be 0); 0 for everybody else */
unsigned int fd_confined_access( struct fd *fd )
{
    return fd->confined_access;
}

/* WineExplorer B369 (docs/SANDBOX_STEP_B.md): what a confined token (current_is_confined) may do to a file or directory
 * is judged before the server changes or hands out anything, against the descriptor of the object found (as file_get_sd
 * makes it), never against the name it was asked by. The check is token_access_check's, unchanged. Everybody else never
 * comes here. */

static unsigned int current_integrity(void)
{
    return token_get_integrity( current->token ? current->token : current->process->token );
}

/* step 3: the rights that the mandatory label of the object pinned as unix_fd (its own stored descriptor's, else what it
 * inherits, else Medium) refuses the current thread; 0 at Medium and above, which never look */
static unsigned int confined_label_denied( int unix_fd, const struct stat *st )
{
    unsigned int integrity = current_integrity();
    const struct security_descriptor *sd;
    struct stat st_now = *st;

    if (integrity >= SECURITY_MANDATORY_MEDIUM_RID) return 0;
    if (!(sd = stored_sd_get( unix_fd, &st_now ))) sd = stored_sd_inherited( unix_fd, st );
    return stored_sd_label_denied( sd, integrity );
}

/* the rights of *access that the current thread gets on the object pinned as unix_fd; *access becomes the granted mask
 * for MAXIMUM_ALLOWED. 0 with STATUS_ACCESS_DENIED */
static int confined_granted( int unix_fd, const struct stat *st, unsigned int *access )
{
    static const struct object_ops ops = { .type = &file_type, .map_access = default_map_access };
    struct object obj = { .ops = &ops };
    struct security_descriptor *made = NULL;
    unsigned int denied, want;
    int managed, ok;

    if (stored_sd_is_key( st ))  /* step 3: never, by any right */
    {
        set_error( STATUS_ACCESS_DENIED );
        return 0;
    }

    /* the order of file_get_sd and dir_get_sd, so that check_object_access judges a handle to it the same way: the
     * managed profile's (files only: for a folder open_fd's own e1s check stands beside this one), a stored one (session
     * 0; both read through the O_PATH pin), else the mode's */
    managed = 0;
    obj.sd = S_ISDIR( st->st_mode ) ? NULL : e1s_profile_file_sd( unix_fd, &managed );
    if (!managed)
    {
        struct stat st_now = *st;

        if (!(obj.sd = (struct security_descriptor *)stored_sd_get( unix_fd, &st_now )) &&
            !(obj.sd = (struct security_descriptor *)stored_sd_inherited( unix_fd, st )))  /* step 3 */
            obj.sd = made = mode_to_sd( st->st_mode, security_unix_uid_to_sid( st->st_uid ),
                                        token_get_primary_group( current->process->token ));
    }
    if (!obj.sd)
    {
        set_error( STATUS_NO_MEMORY );
        return 0;
    }
    /* step 3: below Medium, the label refuses writing up; no label counts as Medium (stored_sd_label_denied) */
    denied = stored_sd_label_denied( obj.sd, current_integrity() );
    if (map_access( *access, &file_type.mapping ) & denied & ~MAXIMUM_ALLOWED)
    {
        free( made );
        set_error( STATUS_ACCESS_DENIED );
        return 0;
    }
    want = *access;
    ok = check_object_access( NULL, &obj, access );
    if (ok && (want & MAXIMUM_ALLOWED)) *access &= ~denied;
    free( made );
    return ok;
}

/* the directory that holds the last component of name, pinned with O_PATH, or -1 with errno; *leaf is that component,
 * in *copy, which the caller frees */
static int confined_open_parent( const char *name, char **copy, const char **leaf )
{
    size_t end;
    char *slash;
    int fd;

    if (!(*copy = strdup( name ))) return -1;
    end = strlen( *copy );
    while (end > 1 && (*copy)[end - 1] == '/') (*copy)[--end] = 0;  /* "dir/" names dir */
    if (!(slash = strrchr( *copy, '/' )))
    {
        *leaf = *copy;
        return sysrun_open( ".", O_PATH | O_DIRECTORY, 0 );
    }
    *leaf = slash + 1;
    if (slash == *copy) return sysrun_open( "/", O_PATH | O_DIRECTORY, 0 );
    *slash = 0;
    fd = sysrun_open( *copy, O_PATH | O_DIRECTORY, 0 );
    *slash = '/';
    return fd;
}

/* the directory pinned as dir_fd grants want (FILE_ADD_FILE, FILE_DELETE_CHILD and the like) */
static int confined_dir_grants( int dir_fd, unsigned int want )
{
    struct stat st;

    if (fstat( dir_fd, &st ))
    {
        file_set_error();
        return 0;
    }
    return confined_granted( dir_fd, &st, &want );
}

/* a leaf below a pinned directory is still the inode it was (st), or still absent (st NULL) */
static int confined_leaf_is( int dir, const char *leaf, const struct stat *st )
{
    struct stat now;

    if (fstatat( dir, leaf, &now, AT_SYMLINK_NOFOLLOW )) return !st && errno == ENOENT;
    return st && now.st_dev == st->st_dev && now.st_ino == st->st_ino;
}

/* the rights of want on the object pinned as pin, an entry leaf of the folder pinned as parent (-1: none known). As on
 * Windows, DELETE is also granted when that folder grants FILE_DELETE_CHILD, and FILE_READ_ATTRIBUTES when it grants
 * FILE_LIST_DIRECTORY; only if the folder holds this very entry by that last component, never for a name like "W/..",
 * "F/.", "/" or a link in W. *granted is what was granted (for MAXIMUM_ALLOWED: all of it) */
static int confined_entry_access( int pin, const struct stat *st, int parent, const char *leaf, unsigned int want,
                                  unsigned int *granted )
{
    static const unsigned int implied[][2] =
    {
        { DELETE,               FILE_DELETE_CHILD },
        { FILE_READ_ATTRIBUTES, FILE_LIST_DIRECTORY },
    };
    const unsigned int by_parent = DELETE | FILE_READ_ATTRIBUTES, maximum = want & MAXIMUM_ALLOWED;
    unsigned int missing, rest, i;

    if (stored_sd_is_key( st ))  /* step 3: nor DELETE through its folder */
    {
        set_error( STATUS_ACCESS_DENIED );
        return 0;
    }
    *granted = want;
    if (confined_granted( pin, st, granted ))
    {
        if (!maximum || !(missing = by_parent & ~*granted)) return 1;
    }
    else
    {
        if (!maximum && !(want & by_parent)) return 0;
        clear_error();
        if (maximum) *granted = 0;
        else if ((rest = want & ~by_parent))
        {
            *granted = rest;
            if (!confined_granted( pin, st, granted )) return 0;
        }
        else *granted = 0;
        missing = maximum ? by_parent & ~*granted : want & by_parent;
    }

    /* never what the object's own label refuses (Windows 11, measured: a Low program may not delete a Medium file, whatever
     * its folder grants) */
    missing &= ~confined_label_denied( pin, st );
    if (missing && parent != -1 && leaf && *leaf && strcmp( leaf, "." ) && strcmp( leaf, ".." ) &&
        confined_leaf_is( parent, leaf, st ))
    {
        for (i = 0; i < ARRAY_SIZE(implied); i++)
        {
            if (!(missing & implied[i][0])) continue;
            if (confined_dir_grants( parent, implied[i][1] )) *granted |= implied[i][0];
            clear_error();
        }
    }
    if (maximum ? *granted : !(want & ~*granted)) return 1;
    set_error( STATUS_ACCESS_DENIED );
    return 0;
}

/* the same for the object pinned as pin that name led to */
static int confined_file_access( int pin, const struct stat *st, const char *name, unsigned int want,
                                 unsigned int *granted )
{
    const char *leaf = NULL;
    char *copy = NULL;
    int parent = confined_open_parent( name, &copy, &leaf ), ret;

    ret = confined_entry_access( pin, st, parent, leaf, want, granted );
    if (parent != -1) close( parent );
    free( copy );
    return ret;
}

/* the pins of one confined open */
struct confined_open
{
    int          pin;     /* the object found, with O_PATH, or -1 */
    struct stat  st;      /* its fstat */
    int          parent;  /* the directory a new entry goes into, with O_PATH, or -1 */
    const char  *leaf;    /* the new entry's name in it */
    char        *copy;    /* holds leaf */
    unsigned int tries;   /* times started again because somebody else was faster */
};

static void confined_open_done( struct confined_open *c )
{
    if (c->pin != -1) close( c->pin );
    if (c->parent != -1) close( c->parent );
    free( c->copy );
    c->pin = c->parent = -1;
    c->copy = NULL;
    c->leaf = NULL;
}

#if defined(__linux__) && !defined(SYS_openat2)
#define SYS_openat2 437  /* the same number on every architecture (S17) */
#endif

/* what the checks of a confined open answer: open on, refuse, or start again (somebody replaced the object meanwhile) */
enum confined_check { CONFINED_OK, CONFINED_REFUSED, CONFINED_AGAIN, CONFINED_NOT_ASKED };

/* name once more, with the kernel refusing every magic link on the way: it must lead to the object st describes.
 * Another object or none is CONFINED_AGAIN: mostly a program that replaces its file in that moment, but also a link taken
 * away for this lookup only and put back for the open (reviewer's C7), so the open starts again and each round asks
 * everything anew (S2); every other failure refuses, but ENOSYS (before 5.6), and in session 0, whose server opens by
 * another way (sysrun_open), the errors of rights that way does not have: CONFINED_NOT_ASKED. Never a fall-back on ENOENT */
static enum confined_check confined_magic_link_check( const char *name, const struct stat *st )
{
#ifdef __linux__
    struct { unsigned long long flags, mode, resolve; } how = { O_PATH | O_CLOEXEC, 0, 0x02 /* RESOLVE_NO_MAGICLINKS */ };
    struct stat again;
    int fd = syscall( SYS_openat2, AT_FDCWD, name, &how, sizeof(how) ), changed;

    if (fd != -1)
    {
        changed = fstat( fd, &again ) || again.st_dev != st->st_dev || again.st_ino != st->st_ino;
        close( fd );
        return changed ? CONFINED_AGAIN : CONFINED_OK;
    }
    if (errno == ENOENT) return CONFINED_AGAIN;
    if (errno != ENOSYS && !(session0_server && (errno == EACCES || errno == EPERM))) return CONFINED_REFUSED;
#endif
    return CONFINED_NOT_ASKED;
}

/* what a confined token never opens through the server, whatever mode and label say (reviewer's C6, S15; step b):
 * - a file of procfs: there the kernel asks who opens it, and that is the server ("self" is the wineserver; another process's
 *   environ, maps or mem as far as the server may), and any name that passes one of procfs's magic links (fd/N, map_files,
 *   root, cwd, exe, also in the middle, also behind an ordinary link somebody left): that is how another process's deleted
 *   file, memfd or section is reached. By the file system and by the kernel's own resolution, not by the name;
 * - a device, but the four that give nothing away: a terminal or a camera the user may read is not the program's */
static enum confined_check confined_special_file( int pin, const struct stat *st, const char *name )
{
    enum confined_check ret;
    const char *leaf;
    char *copy;
    int parent;

    if (sysrun_fs_type( pin, NULL ) == SYSRUN_FS_PROC) return CONFINED_REFUSED;
    if (S_ISCHR( st->st_mode ) || S_ISBLK( st->st_mode ))
    {
        if (!S_ISCHR( st->st_mode ) || major( st->st_rdev ) != 1) return CONFINED_REFUSED;
        switch (minor( st->st_rdev ))
        {
        case 3: case 5: case 8: case 9: break;  /* null, zero, random, urandom */
        default: return CONFINED_REFUSED;
        }
    }
    if ((ret = confined_magic_link_check( name, st )) != CONFINED_NOT_ASKED) return ret;
    ret = CONFINED_OK;
    if ((parent = confined_open_parent( name, &copy, &leaf )) != -1)
    {
        if (sysrun_fs_type( parent, NULL ) == SYSRUN_FS_PROC) ret = CONFINED_REFUSED;
        close( parent );
    }
    free( copy );
    return ret;
}

/* the folder a new entry goes into (open as c->parent, its name in c->copy before c->leaf): the same question as for an
 * existing object, so that no entry is made through /proc/<pid>/cwd or root either (reviewer's S1) */
static enum confined_check confined_special_parent( struct confined_open *c )
{
    enum confined_check ret;
    char *slash = (char *)c->leaf - 1;  /* the leaf follows a slash, unless it is the whole name */
    struct stat st;

    if (sysrun_fs_type( c->parent, NULL ) == SYSRUN_FS_PROC || fstat( c->parent, &st )) return CONFINED_REFUSED;
    if (c->leaf == c->copy) ret = confined_magic_link_check( ".", &st );
    else if (slash == c->copy) ret = confined_magic_link_check( "/", &st );
    else
    {
        *slash = 0;
        ret = confined_magic_link_check( c->copy, &st );
        *slash = '/';
    }
    return ret == CONFINED_NOT_ASKED ? CONFINED_OK : ret;  /* its file system is asked above */
}

/* before open_fd opens anything for a confined token: pin what name leads to, check what the request needs, and give
 * the disposition to open with: an existing object is opened (never created), a missing one is created with O_EXCL
 * below its checked parent. 0 with an error when refused, -1 when the object changed under the checks (start again);
 * errors of the lookup are left to the open itself */
static int confined_open_prepare( struct confined_open *c, const char *name, unsigned int *access,
                                  unsigned int disposition, unsigned int options, unsigned int *open_disp )
{
    unsigned int want = *access, granted;

    *open_disp = disposition;
    if ((c->pin = sysrun_open( name, O_PATH, 0 )) != -1)  /* links are followed, as by the open */
    {
        if (fstat( c->pin, &c->st ))
        {
            file_set_error();
            return 0;
        }
        switch (confined_special_file( c->pin, &c->st, name ))
        {
        case CONFINED_REFUSED: set_error( STATUS_ACCESS_DENIED ); return 0;
        case CONFINED_AGAIN: return -1;
        default: break;
        }
        if (disposition == FILE_CREATE)  /* what O_EXCL and mkdir report */
        {
            set_error( STATUS_OBJECT_NAME_COLLISION );
            return 0;
        }
        /* BXSRV-61: the four devices confined_special_file lets through (null, zero, random, urandom) give nothing
         * away, so they are not judged by the file mode's Medium no-write-up default. NUL is judged at its handle by
         * \Device\Null's descriptor (Windows' own, which lets a Low program write); the others, and /dev/null opened
         * by its path, are plain files that no descriptor judges, which does no harm. Read, write and execute only:
         * nobody gets DELETE, WRITE_DAC or WRITE_OWNER on a device node this way */
        if (S_ISCHR( c->st.st_mode ))
        {
            if (*access & ~(FILE_GENERIC_READ | FILE_GENERIC_WRITE | FILE_GENERIC_EXECUTE | MAXIMUM_ALLOWED))
            {
                set_error( STATUS_ACCESS_DENIED );
                return 0;
            }
            if (*access & MAXIMUM_ALLOWED) *access = FILE_GENERIC_READ | FILE_GENERIC_WRITE;
            if (disposition == FILE_OPEN_IF || disposition == FILE_OVERWRITE_IF || disposition == FILE_SUPERSEDE)
                *open_disp = FILE_OPEN;
            return 1;
        }
        if (disposition == FILE_OVERWRITE || disposition == FILE_OVERWRITE_IF) want |= FILE_WRITE_DATA;
        if (disposition == FILE_SUPERSEDE) want |= FILE_WRITE_DATA | DELETE;
        if (!confined_file_access( c->pin, &c->st, name, want, &granted )) return 0;
        if (*access & MAXIMUM_ALLOWED) *access = granted;
        if (disposition == FILE_OPEN_IF) *open_disp = FILE_OPEN;
        else if (disposition == FILE_OVERWRITE_IF || disposition == FILE_SUPERSEDE) *open_disp = FILE_OVERWRITE;
        return 1;
    }
    /* never create without a checked parent: the open without O_CREAT fails as the pin did (the same lookup), and if
     * somebody made the entry in between, confined_open_is_checked refuses it */
    if (disposition != FILE_OPEN && disposition != FILE_OVERWRITE) *open_disp = FILE_OPEN;
    if (errno != ENOENT || disposition == FILE_OPEN || disposition == FILE_OVERWRITE) return 1;

    /* a new entry: its folder must let this token add one; it gets all that was asked for, but the SACL only with the
     * privilege, as check_object_access asks it also without a descriptor */
    if ((*access & ACCESS_SYSTEM_SECURITY) &&
        !token_system_security_enabled( current->token ? current->token : current->process->token ))
    {
        set_error( STATUS_PRIVILEGE_NOT_HELD );
        return 0;
    }
    if ((c->parent = confined_open_parent( name, &c->copy, &c->leaf )) == -1) return 1;
    switch (confined_special_parent( c ))
    {
    case CONFINED_REFUSED: set_error( STATUS_ACCESS_DENIED ); return 0;
    case CONFINED_AGAIN: return -1;
    default: break;
    }
    if (stored_sd_is_key_name( c->parent, c->leaf ))  /* step 3: a key of its own */
    {
        set_error( STATUS_ACCESS_DENIED );
        return 0;
    }
    if (!confined_dir_grants( c->parent, (options & FILE_DIRECTORY_FILE) ? FILE_ADD_SUBDIRECTORY : FILE_ADD_FILE ))
        return 0;
    *open_disp = FILE_CREATE;
    return 1;
}

/* until a process has started (init_process_done), its opens for reading or running are its loader's: the image, ntdll
 * and the like, which the Windows kernel maps for the creator, before any of the program's code runs. They are judged as
 * the creator's token (new_process keeps it): a creator that is not confined is not checked, as for its own opens; a
 * confined one gets nothing here, and the new process's own token decides */
static int confined_startup_open( unsigned int access, unsigned int disposition )
{
    const struct process *process = current->process;

    return process->startup_state == STARTUP_IN_PROGRESS && process->startup_token &&
           !token_is_confined( process->startup_token ) && disposition == FILE_OPEN &&
           !(access & ~(FILE_GENERIC_READ | FILE_GENERIC_EXECUTE));
}

/* a confined token's handle with none of these rights gets an O_PATH descriptor (fstat works on it, read does not): a
 * readable one would let the client read what the handle may not (get_handle_fd hands the descriptor out whatever the
 * handle's rights are) */
static int confined_query_only( unsigned int access )
{
    return !(access & (FILE_READ_DATA | FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_EXECUTE | FILE_READ_EA | FILE_WRITE_EA |
                       FILE_WRITE_ATTRIBUTES));
}

/* a new file below the checked parent, as open_file_or_dir would open it */
static int confined_create_file( const struct confined_open *c, unsigned int access, mode_t mode )
{
    int rw_mode = O_RDONLY, fd;

    if (access & (FILE_WRITE_DATA | FILE_APPEND_DATA))
        rw_mode = (access & FILE_READ_DATA) ? O_RDWR : O_WRONLY;
    fd = openat( c->parent, c->leaf, rw_mode | O_CREAT | O_EXCL | O_NOFOLLOW | O_NONBLOCK, mode );

    if (fd != -1) sysrun_note_fd( fd, 0 );  /* the notes are kept by number: never an earlier descriptor's */
    return fd;
}

/* a new directory below the checked parent, opened as open_fd opens one */
static int confined_create_dir( const struct confined_open *c, mode_t mode )
{
    int fd;

    if (mkdirat( c->parent, c->leaf, mode | S_IRUSR ) == -1) return -1;
    fd = openat( c->parent, c->leaf, O_RDONLY | O_NONBLOCK | O_DIRECTORY | O_NOFOLLOW );
    if (fd != -1) sysrun_note_fd( fd, 0 );  /* the notes are kept by number: never an earlier descriptor's */
    if (fd != -1 && !(mode & S_IRUSR)) fchmod( fd, mode & 07777 );
    return fd;
}

/* after the open: the descriptor is the object that was checked (an existing one), or the entry made below the checked
 * parent (a new one) */
static int confined_open_is_checked( const struct confined_open *c, int unix_fd )
{
    struct stat st, st_entry;

    if (fstat( unix_fd, &st )) return 0;
    if (c->pin != -1) return st.st_dev == c->st.st_dev && st.st_ino == c->st.st_ino;
    if (c->parent != -1)
        return !fstatat( c->parent, c->leaf, &st_entry, AT_SYMLINK_NOFOLLOW ) &&
               st.st_dev == st_entry.st_dev && st.st_ino == st_entry.st_ino;
    return 0;  /* nothing was pinned, so the pin's lookup failed: what the open found appeared since */
}

/* The name that is kept of an open file: the real one, but of a link its own, in the real folder */
static char *get_unix_name( const char *path, int *is_link )
{
    char *dir, *slash, *can_dir, *ret = NULL;
    struct stat st;

    if ((*is_link = !sysrun_lstat( path, &st ) && S_ISLNK( st.st_mode )) && (dir = strdup( path )))
    {
        if ((slash = strrchr( dir, '/' )) && slash != dir)
        {
            *slash = 0;
            if ((can_dir = sysrun_realpath( dir )))
            {
                if (asprintf( &ret, "%s/%s", can_dir, slash + 1 ) == -1) ret = NULL;
                free( can_dir );
            }
        }
        free( dir );
    }
    return ret ? ret : sysrun_realpath( path );
}

/* BXSRV-37: a name below an open folder is made from the folder's kept name: is that one good for the system group? In session 0,
 * which has no use for the group, sysrun.c looks at every name itself */
static int root_name_ok( struct fd *root )
{
    return !root || session0_server || (sysrun_fd_in_place( root->unix_fd ) && root->closed && root->closed->sysrun == SYSRUN_FD_MACHINE);
}

/* open() wrapper that returns a struct fd with no fd user set */
struct fd *open_fd( struct fd *root, const char *name, struct unicode_str nt_name,
                    mode_t *mode, unsigned int access, unsigned int sharing,
                    unsigned int disposition, unsigned int options )
{
    struct stat st;
    struct closed_fd *closed_fd;
    struct fd *fd;
    int root_fd = -1, locked_dir = 0, name_note, is_link;
    struct e1s_profile_parent e1s_parent = { -1, NULL };
    struct confined_open confined = { -1, { 0 }, -1, NULL, NULL, 0 };
    int is_confined = current_is_confined();  /* B369: the only cost for everybody else */
    const int startup_open = is_confined && confined_startup_open( access, disposition );
    unsigned int open_disp = disposition;
    const unsigned int asked = access;  /* every round of the checks starts from it (MAXIMUM_ALLOWED is replaced) */
    char *path;

    if ((options & FILE_DELETE_ON_CLOSE) && !(access & DELETE))
    {
        set_error( STATUS_INVALID_PARAMETER );
        return NULL;
    }

    if (startup_open) is_confined = 0;  /* as the creator's own open */
    if (!(fd = alloc_fd_object())) return NULL;

    fd->options = options;
    if (!(closed_fd = mem_alloc( sizeof(*closed_fd) )))
    {
        release_object( fd );
        return NULL;
    }

    if (root)
    {
        if ((root_fd = get_unix_fd( root )) == -1) goto error;
        if (fchdir( root_fd ) == -1)
        {
            file_set_error();
            root_fd = -1;
            goto error;
        }
        sysrun_set_base( sysrun_fd_in_place( root_fd ) );
    }

    if ((options & FILE_DIRECTORY_FILE) && is_replace_file_disposition( disposition ))
    {
        set_error( STATUS_INVALID_PARAMETER );
        goto error;
    }

    if (!e1s_profile_check_parent( name, access, disposition != FILE_OPEN && disposition != FILE_OVERWRITE,
                                   mode, &e1s_parent )) goto error;

retry:
    if (is_confined)
    {
        int ready;

        access = asked;
        ready = confined_open_prepare( &confined, name, &access, disposition, options, &open_disp );

        if (ready == -1)  /* replaced under the checks: as below, at most four rounds */
        {
            confined_open_done( &confined );
            if (++confined.tries < 4) goto retry;
            set_error( STATUS_ACCESS_DENIED );
        }
        if (ready != 1) goto error;
    }

    if (options & FILE_DIRECTORY_FILE)
    {
        switch (open_disp)
        {
        case FILE_CREATE:
        case FILE_OPEN_IF:
            if (e1s_parent.fd >= 0) *mode = 0700;
            if (confined.parent != -1 && !session0_server)
            {
                fd->unix_fd = confined_create_dir( &confined, *mode );
                if (fd->unix_fd != -1) goto opened;
                if (errno == EEXIST && disposition == FILE_OPEN_IF) goto again;  /* made by somebody else meanwhile */
                file_set_error();
                goto error;
            }
            if (sysrun_mkdir( name, *mode | S_IRUSR ) != -1)
            {
                locked_dir = !(*mode & S_IRUSR);
                break;
            }
            if (errno == EEXIST && confined.parent != -1 && disposition == FILE_OPEN_IF) goto again;
            if (errno == EEXIST && disposition == FILE_OPEN_IF) break;
            file_set_error();
            goto error;
        case FILE_OPEN:
            if (confined.pin != -1 && confined_query_only( access ))
            {
                fd->unix_fd = sysrun_open( name, O_PATH, 0 );
                goto opened_dir;
            }
            break;
        case FILE_SUPERSEDE:
        case FILE_OVERWRITE:
        case FILE_OVERWRITE_IF:
            set_error( STATUS_INVALID_PARAMETER );
            goto error;
        }
        fd->unix_fd = locked_dir ? open_new_locked_dir( name, *mode ) : sysrun_open( name, O_RDONLY | O_NONBLOCK, *mode );
opened_dir:;
    }
    else
    {
        switch (open_disp)
        {
        case FILE_OPEN:
            if (confined.pin != -1 && confined_query_only( access ))
                fd->unix_fd = sysrun_open( name, O_PATH, 0 );  /* B369: no readable descriptor for a handle that may not read */
            else
                fd->unix_fd = open_file_or_dir( name, access, 0, *mode );
            break;
        case FILE_CREATE:
            if (confined.parent != -1 && !session0_server)
                fd->unix_fd = confined_create_file( &confined, access, *mode );
            else
                fd->unix_fd = open_file_or_dir( name, access, O_CREAT | O_EXCL, *mode );
            if (fd->unix_fd == -1 && errno == EEXIST && confined.parent != -1 && disposition != FILE_CREATE)
                goto again;  /* made by somebody else meanwhile: look again */
            break;
        case FILE_OVERWRITE:
            fd->unix_fd = open_file_or_dir( name, access | FILE_WRITE_DATA, 0, *mode );
            break;
        case FILE_OVERWRITE_IF:
            fd->unix_fd = open_file_or_dir( name, access | FILE_WRITE_DATA, O_CREAT, *mode );
            break;
        case FILE_OPEN_IF:
        case FILE_SUPERSEDE:
            fd->unix_fd = open_file_or_dir( name, access, O_CREAT, *mode );
            break;
        }

        /* a link to a file this process may not write (a font that the system setup links into the Fonts
         * directory) is replaced when the file is to be overwritten, as an existing file is on Windows */
        if (fd->unix_fd == -1 && errno == EACCES && !is_confined &&
            (open_disp == FILE_OVERWRITE_IF ||
             (open_disp == FILE_SUPERSEDE && (access & (FILE_WRITE_DATA | FILE_APPEND_DATA)))))
        {
            char *link_path = dup_fd_name( root, name );
            struct stat st_link;

            if (link_path && !sysrun_lstat( link_path, &st_link ) && S_ISLNK( st_link.st_mode ) &&
                !(root_name_ok( root ) ? sysrun_unlink( link_path ) : unlink( link_path )))
                fd->unix_fd = open_file_or_dir( name, disposition == FILE_OVERWRITE_IF ? access | FILE_WRITE_DATA : access,
                                                O_CREAT | O_EXCL, *mode );
            else errno = EACCES;
            free( link_path );
        }
    }

    /* BXSRV-38: session 0's programs are not led over a user's link, but they can remove it: an open for that alone gets the link itself */
    if (fd->unix_fd == -1 && errno == EACCES && !is_confined && disposition == FILE_OPEN && (access & DELETE) &&
        !(access & ~(DELETE | SYNCHRONIZE | FILE_READ_ATTRIBUTES)))
        fd->unix_fd = sysrun_open_link( name );

    if (fd->unix_fd == -1 && errno == EACCES && !is_confined)  /* B369: no second chance for a confined token */
    {
        fd->unix_fd = open_for_owner( name, access, disposition, &fd->owner_limit );
        if (fd->owner_limit && (access & MAXIMUM_ALLOWED)) access = fd->owner_limit;
    }

    if (fd->unix_fd == -1)
    {
        /* check for trailing slash on file path */
        if ((errno == ENOENT || (errno == ENOTDIR && !(options & FILE_DIRECTORY_FILE))) && name[strlen(name) - 1] == '/')
            set_error( STATUS_OBJECT_NAME_INVALID );
        else
            file_set_error();
        goto error;
    }

opened:
    /* B369: the descriptor must be the object checked; if another writer changed the name meanwhile, look again */
    if (is_confined && !confined_open_is_checked( &confined, fd->unix_fd ))
    {
again:
        if (fd->unix_fd != -1) close( fd->unix_fd );
        fd->unix_fd = -1;
        fd->owner_limit = 0;
        fd->confined_access = 0;
        confined_open_done( &confined );
        if (++confined.tries < 4) goto retry;
        set_error( STATUS_ACCESS_DENIED );
        goto error;
    }
    if (is_confined)
    {
        /* an entry this open made: all that was asked for; else what the check granted */
        fd->confined_access = confined.parent != -1 && (access & MAXIMUM_ALLOWED) ? FILE_ALL_ACCESS : access;
        fd->confined_access |= MAXIMUM_ALLOWED;  /* the mark: a confined open (never a granted right) */
    }
    else if (startup_open) fd->confined_access = access | MAXIMUM_ALLOWED;  /* the handle: what the creator was given */
    confined_open_done( &confined );

    fd->nt_name = dup_nt_name( root, nt_name, &fd->nt_namelen );
    fd->unix_name = NULL;
    fstat( fd->unix_fd, &st );
    *mode = st.st_mode;
    /* a socket file is no file: an O_PATH descriptor of it (B369's query-only open) would let a confined holder connect to it
     * through /proc/self/fd, past the name's permissions and past the walls that come later (sandbox step c, reviewer's C5) */
    if (is_confined && S_ISSOCK( st.st_mode ))
    {
        set_error( STATUS_ACCESS_DENIED );
        goto error;
    }

    /* S13: enforce the registered descriptor before truncation, disposition
     * or returning a Unix fd. Same-UID native opens remain outside Wine. */
    if (!e1s_profile_inherit_fd( &e1s_parent, fd->unix_fd ) || !e1s_profile_check_fd( fd->unix_fd, access )) goto error;
    e1s_profile_close_parent( &e1s_parent );

    /* the user's hive this server serves is in use, as a loaded hive is on Windows (session0.c); before the sharing
     * check and any truncation */
    if (session0_hive_file_in_use( &st, access ))
    {
        set_error( STATUS_SHARING_VIOLATION );
        goto error;
    }

    /* only bother with an inode for normal files and directories, and for a link that is opened itself (sysrun_open_link) */
    if (S_ISREG(st.st_mode) || S_ISDIR(st.st_mode) || S_ISLNK(st.st_mode))
    {
        unsigned int err;
        struct inode *inode = get_inode( st.st_dev, st.st_ino, fd->unix_fd );

        if (!inode)
        {
            /* we can close the fd because there are no others open on the same file,
             * otherwise we wouldn't have failed to allocate a new inode
             */
            goto error;
        }

        name_note = sysrun_get_fd_note( fd->unix_fd );
        if ((path = dup_fd_name( root, name )))
        {
            fd->unix_name = get_unix_name( path, &is_link );
            if (is_link) name_note = sysrun_get_name_note( path );
            free( path );
        }
        if (name_note == SYSRUN_FD_MACHINE)
            name_note = fd->unix_name && root_name_ok( root ) ? sysrun_check_name( fd->unix_name, fd->unix_fd ) : SYSRUN_FD_USERS;

        closed_fd->unix_fd = fd->unix_fd;
        closed_fd->unix_name = fd->unix_name;
        closed_fd->disp_flags = 0;
        closed_fd->sysrun = name_note;
        fd->inode = inode;
        fd->closed = closed_fd;
        fd->cacheable = !inode->device->removable;
        list_add_head( &inode->open, &fd->inode_entry );
        closed_fd = NULL;

        /* check directory options */
        if ((options & FILE_DIRECTORY_FILE) && !S_ISDIR(st.st_mode) && !S_ISLNK(st.st_mode))
        {
            set_error( STATUS_NOT_A_DIRECTORY );
            goto error;
        }
        if ((options & FILE_NON_DIRECTORY_FILE) && S_ISDIR(st.st_mode))
        {
            set_error( STATUS_FILE_IS_A_DIRECTORY );
            goto error;
        }
        if ((err = check_sharing( fd, access, sharing, disposition, options )))
        {
            set_error( err );
            goto error;
        }

        /* can't unlink files if we don't have permission to access, nor read-only directories */
        if ((options & FILE_DELETE_ON_CLOSE) &&
            (disposition == FILE_OPEN || disposition == FILE_OVERWRITE) &&
            (!(st.st_mode & (S_IWUSR | S_IWGRP | S_IWOTH)) ||
             (S_ISDIR( st.st_mode ) && dir_is_readonly( fd->unix_fd ))))
        {
            set_error( STATUS_CANNOT_DELETE );
            goto error;
        }
        if ((options & FILE_DELETE_ON_CLOSE) && !can_remove_file( fd ))
        {
            set_error( STATUS_ACCESS_DENIED );
            goto error;
        }

        fd->closed->disp_flags = (options & FILE_DELETE_ON_CLOSE) ? FILE_DISPOSITION_DELETE : 0;

        if (is_replace_file_disposition( disposition ))
        {
            if (S_ISDIR(st.st_mode))
            {
                set_error( STATUS_OBJECT_NAME_COLLISION );
                goto error;
            }
            ftruncate( fd->unix_fd, 0 );
        }
    }
    else  /* special file */
    {
        if (options & FILE_DELETE_ON_CLOSE)  /* we can't unlink special files */
        {
            set_error( STATUS_INVALID_PARAMETER );
            goto error;
        }
        free( closed_fd );
        fd->cacheable = 1;
    }

#ifdef HAVE_POSIX_FADVISE
    switch (options & (FILE_SEQUENTIAL_ONLY | FILE_RANDOM_ACCESS))
    {
    case FILE_SEQUENTIAL_ONLY:
        posix_fadvise( fd->unix_fd, 0, 0, POSIX_FADV_SEQUENTIAL );
        break;
    case FILE_RANDOM_ACCESS:
        posix_fadvise( fd->unix_fd, 0, 0, POSIX_FADV_RANDOM );
        break;
    }
#endif

    if (root_fd != -1) fchdir( server_dir_fd ); /* go back to the server dir */
    return fd;

error:
    confined_open_done( &confined );
    e1s_profile_close_parent( &e1s_parent );
    release_object( fd );
    free( closed_fd );
    if (root_fd != -1) fchdir( server_dir_fd ); /* go back to the server dir */
    return NULL;
}

/* create an fd for an anonymous file */
/* if the function fails the unix fd is closed */
struct fd *create_anonymous_fd( const struct fd_ops *fd_user_ops, int unix_fd, struct object *user,
                                unsigned int options )
{
    struct fd *fd = alloc_fd_object();

    if (fd)
    {
        set_fd_user( fd, fd_user_ops, user );
        fd->unix_fd = unix_fd;
        fd->options = options;
        sysrun_note_fd( unix_fd, 0 );
        return fd;
    }
    close( unix_fd );
    return NULL;
}

/* retrieve the object that is using an fd */
void *get_fd_user( struct fd *fd )
{
    return fd->user;
}

/* retrieve the opening options for the fd */
unsigned int get_fd_options( struct fd *fd )
{
    return fd->options;
}

/* retrieve the completion flags for the fd */
unsigned int get_fd_comp_flags( struct fd *fd )
{
    return fd->comp_flags;
}

/* check if fd is in overlapped mode */
int is_fd_overlapped( struct fd *fd )
{
    return !(fd->options & (FILE_SYNCHRONOUS_IO_ALERT | FILE_SYNCHRONOUS_IO_NONALERT));
}

/* retrieve the unix fd for an object */
int get_unix_fd( struct fd *fd )
{
    if (fd->unix_fd == -1) set_error( fd->no_fd_status );
    return fd->unix_fd;
}

/* retrieve the suggested mapping address for the fd */
client_ptr_t get_fd_map_address( struct fd *fd )
{
    return fd->map_addr;
}

/* set the suggested mapping address for the fd */
void set_fd_map_address( struct fd *fd, client_ptr_t addr, mem_size_t size )
{
    assert( !fd->map_addr );
    fd->map_addr = addr;
    fd->map_size = size;
}

/* check if two file descriptors point to the same file */
int is_same_file_fd( struct fd *fd1, struct fd *fd2 )
{
    return fd1->inode == fd2->inode;
}

/* allow the fd to be cached (can't be reset once set) */
void allow_fd_caching( struct fd *fd )
{
    fd->cacheable = 1;
}

/* check if fd is on a removable device */
int is_fd_removable( struct fd *fd )
{
    return (fd->inode && fd->inode->device->removable);
}

/* set or clear the fd signaled state */
void set_fd_signaled( struct fd *fd, int signaled )
{
    if (fd->comp_flags & FILE_SKIP_SET_EVENT_ON_HANDLE) return;
    if (signaled) signal_sync( fd->sync );
    else reset_sync( fd->sync );
}

/* check if events are pending and if yes return which one(s) */
int check_fd_events( struct fd *fd, int events )
{
    struct pollfd pfd;

    if (fd->unix_fd == -1) return POLLERR;
    if (fd->inode) return events;  /* regular files are always signaled */

    pfd.fd     = fd->unix_fd;
    pfd.events = events;
    if (poll( &pfd, 1, 0 ) <= 0) return 0;
    return pfd.revents;
}

/* default get_sync() routine for objects that poll() on an fd */
struct object *default_fd_get_sync( struct object *obj )
{
    struct fd *fd = get_obj_fd( obj );
    struct object *sync = get_obj_sync( &fd->obj );
    release_object( fd );
    return sync;
}

/* default get_full_name() routine for objects with an fd */
WCHAR *default_fd_get_full_name( struct object *obj, data_size_t max, data_size_t *ret_len )
{
    struct fd *fd = get_obj_fd( obj );
    WCHAR *ret = NULL;

    if (fd->nt_name)
    {
        *ret_len = fd->nt_namelen;
        ret = memdup( fd->nt_name, fd->nt_namelen );
    }
    release_object( fd );
    if (*ret_len > max) set_error( STATUS_BUFFER_OVERFLOW );
    return ret;
}

int default_fd_get_poll_events( struct fd *fd )
{
    int events = 0;

    if (async_waiting( &fd->read_q )) events |= POLLIN;
    if (async_waiting( &fd->write_q )) events |= POLLOUT;
    return events;
}

/* default handler for poll() events */
void default_poll_event( struct fd *fd, int event )
{
    if (event & (POLLIN | POLLERR | POLLHUP)) async_wake_up( &fd->read_q, STATUS_ALERTED );
    if (event & (POLLOUT | POLLERR | POLLHUP)) async_wake_up( &fd->write_q, STATUS_ALERTED );

    /* if an error occurred, stop polling this fd to avoid busy-looping */
    if (event & (POLLERR | POLLHUP)) set_fd_events( fd, -1 );
    else if (!fd->inode) set_fd_events( fd, get_poll_events( fd ) );
}

void fd_queue_async( struct fd *fd, struct async *async, int type )
{
    struct async_queue *queue;

    switch (type)
    {
    case ASYNC_TYPE_READ:
        queue = &fd->read_q;
        break;
    case ASYNC_TYPE_WRITE:
        queue = &fd->write_q;
        break;
    case ASYNC_TYPE_WAIT:
        queue = &fd->wait_q;
        break;
    default:
        queue = NULL;
        assert(0);
    }

    queue_async( queue, async );

    if (type != ASYNC_TYPE_WAIT)
    {
        if (!fd->inode)
            set_fd_events( fd, get_poll_events( fd ) );
        else  /* regular files are always ready for read and write */
            async_wake_up( queue, STATUS_ALERTED );
    }
}

void fd_async_wake_up( struct fd *fd, int type, unsigned int status )
{
    switch (type)
    {
    case ASYNC_TYPE_READ:
        async_wake_up( &fd->read_q, status );
        break;
    case ASYNC_TYPE_WRITE:
        async_wake_up( &fd->write_q, status );
        break;
    case ASYNC_TYPE_WAIT:
        async_wake_up( &fd->wait_q, status );
        break;
    default:
        assert(0);
    }
}

void fd_cancel_async( struct fd *fd, struct async *async )
{
    if (fd->fd_ops->cancel_async) fd->fd_ops->cancel_async( fd, async );
    else async_terminate( async, STATUS_CANCELLED );
}

void fd_reselect_async( struct fd *fd, struct async_queue *queue )
{
    if (fd->fd_ops->reselect_async) fd->fd_ops->reselect_async( fd, queue );
    else default_fd_reselect_async( fd, queue );
}

void default_fd_queue_async( struct fd *fd, struct async *async, int type, int count )
{
    fd_queue_async( fd, async, type );
    set_error( STATUS_PENDING );
}

/* default reselect_async() fd routine */
void default_fd_reselect_async( struct fd *fd, struct async_queue *queue )
{
    if (queue == &fd->read_q || queue == &fd->write_q)
    {
        int poll_events = get_poll_events( fd );
        int events = check_fd_events( fd, poll_events );
        if (events) fd_poll_event( fd, events );
        else set_fd_events( fd, poll_events );
    }
}

static int is_dir_empty( int fd )
{
    DIR *dir;
    int empty;
    struct dirent *de;

    int orig = fd;

    if ((fd = dup( fd )) == -1)
        return -1;

    if (!(dir = fdopendir( fd )))
    {
        int err = errno;  /* before close() */

        close( fd );
        /* B369: a confined token's handle without reading rights holds an O_PATH descriptor, which cannot be listed */
        if (err != EBADF || (fd = openat( orig, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC )) == -1)
        {
            if (err != EBADF) errno = err;
            return -1;
        }
        if (!(dir = fdopendir( fd )))
        {
            close( fd );
            return -1;
        }
    }

    rewinddir( dir );
    empty = 1;
    while (empty && (de = readdir( dir )))
    {
        if (!strcmp( de->d_name, "." ) || !strcmp( de->d_name, ".." )) continue;
        empty = 0;
    }
    closedir( dir );
    return empty;
}

/* close all Unix file descriptors on a device to allow unmounting it */
static void unmount_device( dev_t dev )
{
    unsigned int i;
    struct device *device;
    struct inode *inode;
    struct fd *fd;

    if (!(device = get_device( dev, -1 ))) return;

    for (i = 0; i < INODE_HASH_SIZE; i++)
    {
        LIST_FOR_EACH_ENTRY( inode, &device->inode_hash[i], struct inode, entry )
        {
            LIST_FOR_EACH_ENTRY( fd, &inode->open, struct fd, inode_entry )
            {
                unmount_fd( fd );
            }
            inode_close_pending( inode, 0 );
        }
    }
    /* remove it from the hash table */
    list_remove( &device->entry );
    list_init( &device->entry );
    release_object( device );
}

#ifndef XATTR_USER_PREFIX
# define XATTR_USER_PREFIX "user."
#endif
#ifndef XATTR_USER_PREFIX_LEN
# define XATTR_USER_PREFIX_LEN (sizeof(XATTR_USER_PREFIX) - 1)
#endif

#define XATTR_REPARSE XATTR_USER_PREFIX "WINEREPARSE"

int xattr_fset( int filedes, const char *name, const void *value, size_t size )
{
#ifdef HAVE_SYS_XATTR_H
# ifdef XATTR_ADDITIONAL_OPTIONS
    return fsetxattr( filedes, name, value, size, 0, 0 );
# else
    return fsetxattr( filedes, name, value, size, 0 );
# endif
#elif defined(HAVE_SYS_EXTATTR_H)
    return extattr_set_fd( filedes, EXTATTR_NAMESPACE_USER, &name[XATTR_USER_PREFIX_LEN],
                           value, size );
#else
    errno = ENOSYS;
    return -1;
#endif
}

/* xattr_fget by path (WineExplorer stored descriptors: a one-call probe of a parent directory) */
int xattr_get( const char *path, const char *name, void *value, size_t size )
{
#ifdef HAVE_SYS_XATTR_H
# ifdef XATTR_ADDITIONAL_OPTIONS
    return getxattr( path, name, value, size, 0, 0 );
# else
    return getxattr( path, name, value, size );
# endif
#elif defined(HAVE_SYS_EXTATTR_H)
    return extattr_get_file( path, EXTATTR_NAMESPACE_USER, &name[XATTR_USER_PREFIX_LEN], value, size );
#else
    errno = ENOSYS;
    return -1;
#endif
}

int xattr_fget( int filedes, const char *name, void *value, size_t size )
{
#ifdef HAVE_SYS_XATTR_H
# ifdef XATTR_ADDITIONAL_OPTIONS
    return fgetxattr( filedes, name, value, size, 0, 0 );
# else
    return fgetxattr( filedes, name, value, size );
# endif
#elif defined(HAVE_SYS_EXTATTR_H)
    return extattr_get_fd( filedes, EXTATTR_NAMESPACE_USER, &name[XATTR_USER_PREFIX_LEN],
                           value, size );
#else
    errno = ENOSYS;
    return -1;
#endif
}

/* a directory's read-only attribute, which ntdll keeps in the Samba DOS attribute xattr ("0x<hex>"), not in the
 * Unix mode: Windows 11 (measured) refuses to delete such a directory and lets files be created in it */
static int dir_is_readonly( int unix_fd )
{
    char data[16], *end;
    long val;
    int len = xattr_fget( unix_fd, XATTR_USER_PREFIX "DOSATTRIB", data, sizeof(data) - 1 );

    if (len <= 2 || data[0] != '0' || data[1] != 'x') return 0;
    data[len] = 0;
    val = strtol( data, &end, 16 );
    return !*end && (val & FILE_ATTRIBUTE_READONLY);
}

int xattr_fremove( int filedes, const char *name )
{
#ifdef HAVE_SYS_XATTR_H
# ifdef XATTR_ADDITIONAL_OPTIONS
    return fremovexattr( filedes, name, 0 );
# else
    return fremovexattr( filedes, name );
# endif
#elif defined(HAVE_SYS_EXTATTR_H)
    return extattr_delete_fd( filedes, EXTATTR_NAMESPACE_USER, &name[XATTR_USER_PREFIX_LEN] );
#else
    errno = ENOSYS;
    return -1;
#endif
}

/* the rename of a reparse point's file to or from "name?". For a confined token (B369) the name must still lead to this
 * very file (another program may have put a new one there), and the rename never replaces an entry that is there, which
 * would delete another file by its name. Fails with errno set; the callers set the status */
static int reparse_rename( struct fd *fd, const char *new_name )
{
    const int machine = fd->closed->sysrun == SYSRUN_FD_MACHINE;
    const char *leaf;
    struct stat st;
    char *copy = NULL;
    int dir, ret = -1;

    if (!current_is_confined()) return sysrun_rename( fd->unix_name, machine, new_name, machine );
    if (fstat( fd->unix_fd, &st )) return -1;
    if ((dir = confined_open_parent( fd->unix_name, &copy, &leaf )) == -1)
    {
        free( copy );
        return -1;
    }
    if (!confined_leaf_is( dir, leaf, &st )) errno = EACCES;
#if defined(__linux__) && defined(SYS_renameat2)
    else if (!session0_server)
        ret = syscall( SYS_renameat2, AT_FDCWD, fd->unix_name, AT_FDCWD, new_name, 1 /* RENAME_NOREPLACE */ ) ? -1 : 0;
#endif
    else if (!sysrun_lstat( new_name, &(struct stat){ 0 } ) || errno != ENOENT) errno = EEXIST;
    else ret = sysrun_rename( fd->unix_name, machine, new_name, machine );
    close( dir );
    free( copy );
    return ret;
}

static void set_reparse_point( struct fd *fd, struct async *async )
{
    char *reparse_name;
    struct stat st;
    size_t len;
    int raised, owner, ret;

    if (!fd->unix_name)
    {
        set_error( STATUS_OBJECT_TYPE_MISMATCH );
        return;
    }

    if (fstat( fd->unix_fd, &st ) == -1)
    {
        file_set_error();
        return;
    }

    if (S_ISDIR(st.st_mode) && !is_dir_empty( fd->unix_fd ))
    {
        set_error( STATUS_DIRECTORY_NOT_EMPTY );
        return;
    }

    /* WineExplorer BXSRV-25: for an extended attribute the kernel asks for write access to the file, not to the descriptor */
    raised = sysrun_raise_for_fd( fd->unix_fd );
    owner = sysrun_owner_raise( fd->unix_fd, &st );
    if ((ret = xattr_fset( fd->unix_fd, XATTR_REPARSE, get_req_data(), get_req_data_size() )) < 0) file_set_error();
    sysrun_owner_drop( owner );
    sysrun_drop( raised );
    if (ret < 0) return;

    len = strlen( fd->unix_name );
    if (fd->unix_name[len - 1] != '?')
    {
        /* we are adding a reparse point where there previously was not one;
         * move the file out of the way so open attempts will fail */

        if (!(reparse_name = mem_alloc( len + 2 ))) return;
        memcpy( reparse_name, fd->unix_name, len );
        strcpy( reparse_name + len, "?" );

        if (reparse_rename( fd, reparse_name ))
        {
            file_set_error();
            free( reparse_name );
            return;
        }
        free( fd->unix_name );
        fd->closed->unix_name = fd->unix_name = reparse_name;
    }
}

static void get_reparse_point( struct fd *fd, struct async *async )
{
    /* we can't just allocate get_reply_max_size() here;
     * Linux won't return any data if the size is too small */
    char buffer[MAXIMUM_REPARSE_DATA_BUFFER_SIZE];
    int ret;

    if (!fd->unix_name)
    {
        set_error( STATUS_OBJECT_TYPE_MISMATCH );
        return;
    }

    if (!get_reply_max_size())
    {
        set_error( STATUS_INVALID_USER_BUFFER );
        return;
    }

    if (fd->unix_name[strlen( fd->unix_name ) - 1] != '?')
    {
        set_error( STATUS_NOT_A_REPARSE_POINT );
        return;
    }

    if (get_reply_max_size() < sizeof(REPARSE_GUID_DATA_BUFFER))
    {
        set_error( STATUS_BUFFER_TOO_SMALL );
        return;
    }

    ret = xattr_fget( fd->unix_fd, XATTR_REPARSE, buffer, sizeof(buffer) );
    if (ret >= 0)
    {
        if (ret > get_reply_max_size())
        {
            set_error( STATUS_BUFFER_OVERFLOW );
            ret = get_reply_max_size();
        }
        set_reply_data( buffer, ret );
    }
    else file_set_error();
}

static void delete_reparse_point( struct fd *fd, struct async *async )
{
    const REPARSE_DATA_BUFFER *data = get_req_data();
    int raised, owner;
    char *base_name;
    struct stat st;
    size_t len;

    if (!fd->unix_name)
    {
        set_error( STATUS_OBJECT_TYPE_MISMATCH );
        return;
    }

    if (!get_req_data_size())
    {
        set_error( STATUS_INVALID_BUFFER_SIZE );
        return;
    }

    len = strlen( fd->unix_name );
    if (fd->unix_name[len - 1] != '?')
    {
        set_error( STATUS_NOT_A_REPARSE_POINT );
        return;
    }

    if (get_req_data_size() != sizeof(REPARSE_DATA_BUFFER) || data->ReparseDataLength)
    {
        set_error( STATUS_IO_REPARSE_DATA_INVALID );
        return;
    }

    if (!data->ReparseTag)
    {
        set_error( STATUS_IO_REPARSE_TAG_INVALID );
        return;
    }

    if (!(base_name = mem_alloc( len )))
        return;
    memcpy( base_name, fd->unix_name, len - 1 );
    base_name[len - 1] = 0;

    if (reparse_rename( fd, base_name ) < 0)
    {
        file_set_error();
        free( base_name );
        return;
    }

    free( fd->unix_name );
    fd->closed->unix_name = fd->unix_name = base_name;

    raised = sysrun_raise_for_fd( fd->unix_fd );
    owner = !fstat( fd->unix_fd, &st ) && sysrun_owner_raise( fd->unix_fd, &st );
    xattr_fremove( fd->unix_fd, XATTR_REPARSE );
    sysrun_owner_drop( owner );
    sysrun_drop( raised );
}

/* default get_file_info() routine */
void default_fd_get_file_info( struct fd *fd, obj_handle_t handle, unsigned int info_class )
{
    switch (info_class)
    {
    case FileAccessInformation:
        {
            FILE_ACCESS_INFORMATION info;
            if (get_reply_max_size() < sizeof(info))
            {
                set_error( STATUS_INFO_LENGTH_MISMATCH );
                return;
            }
            info.AccessFlags = get_handle_access( current->process, handle );
            set_reply_data( &info, sizeof(info) );
            break;
        }
    case FileModeInformation:
        {
            FILE_MODE_INFORMATION info;
            if (get_reply_max_size() < sizeof(info))
            {
                set_error( STATUS_INFO_LENGTH_MISMATCH );
                return;
            }
            info.Mode = fd->options & ( FILE_WRITE_THROUGH
                                      | FILE_SEQUENTIAL_ONLY
                                      | FILE_NO_INTERMEDIATE_BUFFERING
                                      | FILE_SYNCHRONOUS_IO_ALERT
                                      | FILE_SYNCHRONOUS_IO_NONALERT );
            set_reply_data( &info, sizeof(info) );
            break;
        }
    case FileIoCompletionNotificationInformation:
        {
            FILE_IO_COMPLETION_NOTIFICATION_INFORMATION info;
            if (get_reply_max_size() < sizeof(info))
            {
                set_error( STATUS_INFO_LENGTH_MISMATCH );
                return;
            }
            info.Flags = fd->comp_flags;
            set_reply_data( &info, sizeof(info) );
            break;
        }
    case WineFileUnixNameInformation:
        if (fd->unix_name)
        {
            data_size_t len = strlen( fd->unix_name );
            data_size_t data_len = offsetof( WINE_FILE_UNIX_NAME_INFORMATION, Name[len] );
            WINE_FILE_UNIX_NAME_INFORMATION *info;

            if (get_reply_max_size() < sizeof(*info))
            {
                set_error( STATUS_INFO_LENGTH_MISMATCH );
                return;
            }
            if (get_reply_max_size() < data_len)
            {
                set_error( STATUS_BUFFER_OVERFLOW );
                data_len = sizeof(*info);
            }
            if (!(info = set_reply_data_size( data_len ))) break;
            info->Length = len;
            memcpy( info->Name, fd->unix_name, data_len - sizeof(*info) );
        }
        else set_error( STATUS_OBJECT_TYPE_MISMATCH );
        break;
    default:
        set_error( STATUS_NOT_IMPLEMENTED );
    }
}

static void set_fd_eof( struct fd *fd, file_pos_t eof )
{
    struct stat st;

    if (!fd->inode)
    {
        set_error( STATUS_OBJECT_TYPE_MISMATCH );
        return;
    }

    if (fd->unix_fd == -1)
    {
        set_error( fd->no_fd_status );
        return;
    }
    if (fstat( fd->unix_fd, &st) == -1)
    {
        file_set_error();
        return;
    }
    if (eof < st.st_size)
    {
        struct fd *fd_ptr;
        LIST_FOR_EACH_ENTRY( fd_ptr, &fd->inode->open, struct fd, inode_entry )
        {
            if (fd_ptr->access & FILE_MAPPING_ACCESS)
            {
                set_error( STATUS_USER_MAPPED_FILE );
                return;
            }
        }
        if (ftruncate( fd->unix_fd, eof ) == -1) file_set_error();
    }
    else grow_file( fd->unix_fd, eof );
}

/* default set_file_info() routine */
void default_fd_set_file_info( struct fd *fd, struct async *async, unsigned int info_class )
{
    switch (info_class)
    {
    case FileIoCompletionNotificationInformation:
        {
            const FILE_IO_COMPLETION_NOTIFICATION_INFORMATION *info = get_req_data();

            if (get_req_data_size() < sizeof(*info))
            {
                set_error( STATUS_INFO_LENGTH_MISMATCH );
                return;
            }

            if (is_fd_overlapped( fd ))
            {
                if (info->Flags & FILE_SKIP_SET_EVENT_ON_HANDLE)
                    set_fd_signaled( fd, 0 );
                /* removing flags is not allowed */
                fd->comp_flags |= info->Flags & ( FILE_SKIP_COMPLETION_PORT_ON_SUCCESS
                                                | FILE_SKIP_SET_EVENT_ON_HANDLE
                                                | FILE_SKIP_SET_USER_EVENT_ON_FAST_IO );
            }
            else set_error( STATUS_INVALID_PARAMETER );
            break;
        }

    case FileEndOfFileInformation:
        {
            const FILE_END_OF_FILE_INFORMATION *info = get_req_data();

            if (get_req_data_size() < sizeof(*info))
            {
                set_error( STATUS_INVALID_PARAMETER_3 );
                return;
            }

            set_fd_eof( fd, info->EndOfFile.QuadPart );
            break;
        }

    default:
        set_error( STATUS_NOT_IMPLEMENTED );
    }
}

/* default ioctl() routine */
void default_fd_ioctl( struct fd *fd, ioctl_code_t code, struct async *async )
{
    switch(code)
    {
    case FSCTL_SET_REPARSE_POINT:
        set_reparse_point( fd, async );
        break;

    case FSCTL_GET_REPARSE_POINT:
        get_reparse_point( fd, async );
        break;

    case FSCTL_DELETE_REPARSE_POINT:
        delete_reparse_point( fd, async );
        break;

    default:
        set_error( STATUS_NOT_SUPPORTED );
    }
}

/* same as get_handle_obj but retrieve the struct fd associated to the object */
static struct fd *get_handle_fd_obj( struct process *process, obj_handle_t handle,
                                     unsigned int access )
{
    struct fd *fd = NULL;
    struct object *obj;

    if ((obj = get_handle_obj( process, handle, access, NULL )))
    {
        fd = get_obj_fd( obj );
        release_object( obj );
    }
    return fd;
}

/* WineExplorer B300: the same for a request that does something without asking for a right on the handle: refused on a file
 * opened for its owner's rights only */
static struct fd *get_unlimited_fd_obj( struct process *process, obj_handle_t handle, unsigned int access )
{
    struct fd *fd = get_handle_fd_obj( process, handle, access );

    if (!fd || !fd->owner_limit) return fd;
    set_error( STATUS_ACCESS_DENIED );
    release_object( fd );
    return NULL;
}

/* set disposition for the fd */
static void set_fd_disposition( struct fd *fd, unsigned int flags )
{
    struct stat st;

    if (!fd->inode)
    {
        set_error( STATUS_OBJECT_TYPE_MISMATCH );
        return;
    }

    if (fd->unix_fd == -1)
    {
        set_error( fd->no_fd_status );
        return;
    }

    if (flags & FILE_DISPOSITION_DELETE)
    {
        struct fd *fd_ptr;

        LIST_FOR_EACH_ENTRY( fd_ptr, &fd->inode->open, struct fd, inode_entry )
        {
            if (fd_ptr->access & FILE_MAPPING_ACCESS)
            {
                set_error( STATUS_CANNOT_DELETE );
                return;
            }
        }

        if (fstat( fd->unix_fd, &st ) == -1)
        {
            file_set_error();
            return;
        }
        if (S_ISREG( st.st_mode ))  /* can't unlink files we don't have permission to write */
        {
            if (!(flags & FILE_DISPOSITION_IGNORE_READONLY_ATTRIBUTE) &&
                !(st.st_mode & (S_IWUSR | S_IWGRP | S_IWOTH)))
            {
                set_error( STATUS_CANNOT_DELETE );
                return;
            }
        }
        else if (S_ISDIR( st.st_mode ) && removes_link( fd->closed, flags )) ;  /* nothing of the directory is touched */
        else if (S_ISDIR( st.st_mode ))  /* can't remove read-only or non-empty directories */
        {
            /* Windows 11 (measured): read-only first, also for a non-empty directory */
            if (!(flags & FILE_DISPOSITION_IGNORE_READONLY_ATTRIBUTE) && dir_is_readonly( fd->unix_fd ))
            {
                set_error( STATUS_CANNOT_DELETE );
                return;
            }
            switch (is_dir_empty( fd->unix_fd ))
            {
            case -1:
                file_set_error();
                return;
            case 0:
                set_error( STATUS_DIRECTORY_NOT_EMPTY );
                return;
            }
        }
        else if (!S_ISLNK( st.st_mode ))  /* can't unlink special files */
        {
            set_error( STATUS_INVALID_PARAMETER );
            return;
        }
        if (!can_remove_file( fd ))
        {
            set_error( STATUS_ACCESS_DENIED );
            return;
        }
    }

    if (flags & FILE_DISPOSITION_ON_CLOSE)
        fd->options &= ~FILE_DELETE_ON_CLOSE;

    fd->closed->disp_flags =
        (flags & (FILE_DISPOSITION_DELETE | FILE_DISPOSITION_POSIX_SEMANTICS)) |
        ((fd->options & FILE_DELETE_ON_CLOSE) ? FILE_DISPOSITION_DELETE : 0);
}

/* WineExplorer B369: a rename or hard link for a confined token (set_fd_name's rules, judged for this token). The source
 * handle's rights were checked by the request; here the new name's folder must let it add an entry and a replaced entry
 * must let it delete that one. The source and destination folders are pinned, both leaves are compared once more
 * directly before renameat/linkat (which do not follow the leaf), and a new name that is expected absent is never
 * replaced (RENAME_NOREPLACE). What remains is the time between that comparison and the system call: only another
 * writer to these folders can use it (requests are handled one at a time), docs/SANDBOX_STEP_B.md. Returns 1 when done,
 * 2 when there was nothing to do (the name already is this file), 3 when allowed and left to set_fd_name (session 0),
 * 0 with an error */
static int confined_set_fd_name( struct fd *fd, const char *name, int create_link, unsigned int flags )
{
    const unsigned int replace = flags & FILE_RENAME_REPLACE_IF_EXISTS;
    const char *src_leaf, *dst_leaf;
    char *src_copy = NULL, *dst_copy = NULL;
    int src_dir = -1, dst_dir = -1, old = -1, exists, ret = 0;
    struct stat st_src, st_old, st_target;
    unsigned int granted;
    struct inode *inode;

    if (fstat( fd->unix_fd, &st_src ))
    {
        file_set_error();
        goto done;
    }
    if ((src_dir = confined_open_parent( fd->unix_name, &src_copy, &src_leaf )) == -1 ||
        (dst_dir = confined_open_parent( name, &dst_copy, &dst_leaf )) == -1)
    {
        file_set_error();
        goto done;
    }
    /* the source is still where its kept name says; never the key, nor onto its name (step 3) */
    if (!confined_leaf_is( src_dir, src_leaf, &st_src ) || stored_sd_is_key( &st_src ) ||
        stored_sd_is_key_name( dst_dir, dst_leaf ))
    {
        set_error( STATUS_ACCESS_DENIED );
        goto done;
    }
    if (!confined_dir_grants( dst_dir, S_ISDIR( st_src.st_mode ) ? FILE_ADD_SUBDIRECTORY : FILE_ADD_FILE )) goto done;

    if ((exists = !fstatat( dst_dir, dst_leaf, &st_old, AT_SYMLINK_NOFOLLOW )))
    {
        /* the same rules as set_fd_name, on the entry itself */
        if (st_old.st_dev == st_src.st_dev && st_old.st_ino == st_src.st_ino)
        {
            if (create_link && !replace) set_error( STATUS_OBJECT_NAME_COLLISION );
            ret = 2;
            goto done;
        }
        if (!replace)
        {
            set_error( STATUS_OBJECT_NAME_COLLISION );
            goto done;
        }
        if (!S_ISREG( st_old.st_mode ) || session0_hive_file_in_use( &st_old, ~0u ) ||
            (!(st_old.st_mode & (S_IWUSR | S_IWGRP | S_IWOTH)) && !(flags & FILE_RENAME_IGNORE_READONLY_ATTRIBUTE)))
        {
            set_error( STATUS_ACCESS_DENIED );
            goto done;
        }
        if ((inode = get_inode( st_old.st_dev, st_old.st_ino, -1 )))
        {
            int is_empty = list_empty( &inode->open );
            release_object( inode );
            if (!is_empty)
            {
                set_error( STATUS_ACCESS_DENIED );
                goto done;
            }
        }
        /* replacing it deletes it */
        if ((old = openat( dst_dir, dst_leaf, O_PATH | O_NOFOLLOW )) == -1 || fstat( old, &st_target ) ||
            st_target.st_ino != st_old.st_ino || st_target.st_dev != st_old.st_dev)
        {
            set_error( STATUS_ACCESS_DENIED );
            goto done;
        }
        if (!confined_entry_access( old, &st_target, dst_dir, dst_leaf, DELETE, &granted )) goto done;  /* the pinned folder */
    }
    else if (errno != ENOENT)
    {
        file_set_error();
        goto done;
    }

    /* directly before the change: both leaves are still what was checked */
    if (!confined_leaf_is( src_dir, src_leaf, &st_src ) || !confined_leaf_is( dst_dir, dst_leaf, exists ? &st_old : NULL ))
    {
        set_error( STATUS_ACCESS_DENIED );
        goto done;
    }
    /* session 0 keeps its own rules for the change itself (sysrun.c): set_fd_name does it by name */
    if (session0_server)
    {
        ret = 3;
        goto done;
    }
    if (exists && (create_link || S_ISDIR( st_src.st_mode )) && unlinkat( dst_dir, dst_leaf, 0 ))
    {
        file_set_error();
        goto done;
    }
    if (create_link)
    {
        if (linkat( src_dir, src_leaf, dst_dir, dst_leaf, 0 )) file_set_error();
        else ret = 1;
        goto done;
    }
#if defined(__linux__) && defined(SYS_renameat2)
    if (!exists)
    {
        if (!syscall( SYS_renameat2, src_dir, src_leaf, dst_dir, dst_leaf, 1 /* RENAME_NOREPLACE */ ))
        {
            ret = 1;
            goto done;
        }
        if (errno == EEXIST)  /* made by somebody else meanwhile */
        {
            set_error( STATUS_OBJECT_NAME_COLLISION );
            goto done;
        }
        if (errno != EINVAL && errno != ENOSYS)
        {
            file_set_error();
            goto done;
        }
        /* a file system without RENAME_NOREPLACE: the absent leaf was compared above */
    }
#endif
    if (renameat( src_dir, src_leaf, dst_dir, dst_leaf )) file_set_error();
    else ret = 1;

done:
    if (old != -1) close( old );
    if (src_dir != -1) close( src_dir );
    if (dst_dir != -1) close( dst_dir );
    free( src_copy );
    free( dst_copy );
    return ret;
}

/* set new name for the fd */
static void set_fd_name( struct fd *fd, struct fd *root, const char *nameptr, data_size_t len,
                         struct unicode_str nt_name, int create_link, unsigned int flags )
{
    struct inode *inode;
    struct stat st, st2;
    char *name;
    const unsigned int replace = flags & FILE_RENAME_REPLACE_IF_EXISTS;
    const int name_ok = root_name_ok( root );
    int is_link;

    if (!fd->inode || !fd->unix_name)
    {
        set_error( STATUS_OBJECT_TYPE_MISMATCH );
        return;
    }
    if (fd->unix_fd == -1)
    {
        set_error( fd->no_fd_status );
        return;
    }

    if (!len || ((nameptr[0] == '/') ^ !root))
    {
        set_error( STATUS_OBJECT_PATH_SYNTAX_BAD );
        return;
    }
    if (!(name = mem_alloc( len + 2 ))) return;
    memcpy( name, nameptr, len );
    if (fd->unix_name[strlen( fd->unix_name ) - 1] == '?' && name[len - 1] != '?')
        name[len++] = '?';
    name[len] = 0;

    if (root)
    {
        char *combined_name = dup_fd_name( root, name );
        if (!combined_name)
        {
            set_error( STATUS_NO_MEMORY );
            goto failed;
        }
        free( name );
        name = combined_name;
    }

    /* when creating a hard link, source cannot be a dir */
    if (create_link && !fstat( fd->unix_fd, &st ) && S_ISDIR( st.st_mode ))
    {
        set_error( STATUS_FILE_IS_A_DIRECTORY );
        goto failed;
    }

    /* step 3: an entry without a stored descriptor keeps what it has when it goes into a folder with one */
    stored_sd_before_move( fd->unix_fd, name );

    /* B369: a confined token's rename or link is judged, and outside session 0 done, for it */
    if (current_is_confined())
    {
        switch (confined_set_fd_name( fd, name, create_link, flags ))
        {
        case 0:
            goto failed;
        case 1:
            if (!create_link) goto renamed;
            if (!fstat( fd->unix_fd, &st )) sysrun_log_user_file( &st, name, 1 );
            /* fall through */
        case 2:
            free( name );
            return;
        }
    }

    if (!sysrun_stat( name, &st ))
    {
        if (!fstat( fd->unix_fd, &st2 ) && st.st_ino == st2.st_ino && st.st_dev == st2.st_dev)
        {
            if (create_link && !replace) set_error( STATUS_OBJECT_NAME_COLLISION );
            free( name );
            return;
        }

        if (!replace)
        {
            set_error( STATUS_OBJECT_NAME_COLLISION );
            goto failed;
        }

        /* can't replace directories or special files, or the user's hive this server serves (session0.c) */
        if (!S_ISREG( st.st_mode ) || session0_hive_file_in_use( &st, ~0u ))
        {
            set_error( STATUS_ACCESS_DENIED );
            goto failed;
        }

        /* read-only files cannot be replaced */
        if (!(st.st_mode & (S_IWUSR | S_IWGRP | S_IWOTH)) &&
            !(flags & FILE_RENAME_IGNORE_READONLY_ATTRIBUTE))
        {
            set_error( STATUS_ACCESS_DENIED );
            goto failed;
        }

        /* can't replace an opened file */
        if ((inode = get_inode( st.st_dev, st.st_ino, -1 )))
        {
            int is_empty = list_empty( &inode->open );
            release_object( inode );
            if (!is_empty)
            {
                set_error( STATUS_ACCESS_DENIED );
                goto failed;
            }
        }

        /* link() expects that the target doesn't exist */
        /* rename() cannot replace files with directories */
        if (create_link || S_ISDIR( st2.st_mode ))
        {
            if (name_ok ? sysrun_unlink( name ) : unlink( name ))
            {
                file_set_error();
                goto failed;
            }
        }
    }

    if (create_link)
    {
        if (sysrun_link( fd->unix_name, fd->closed->sysrun == SYSRUN_FD_MACHINE, name, name_ok ))
            file_set_error();
        else if (!fstat( fd->unix_fd, &st ))
            sysrun_log_user_file( &st, name, 1 );
        free( name );
        return;
    }

    if (sysrun_rename( fd->unix_name, fd->closed->sysrun == SYSRUN_FD_MACHINE, name, name_ok ))
    {
        file_set_error();
        goto failed;
    }

renamed:
    if (!fstat( fd->unix_fd, &st )) sysrun_log_user_file( &st, name, 0 );

    if (is_file_executable( fd->unix_name ) != is_file_executable( name ) && !fstat( fd->unix_fd, &st ))
    {
        if (is_file_executable( name ))
            /* set executable bit where read bit is set */
            st.st_mode |= (st.st_mode & 0444) >> 2;
        else
            st.st_mode &= ~0111;
        sysrun_fchmod( fd->unix_fd, st.st_mode );
    }

    free( fd->nt_name );
    fd->nt_name = dup_nt_name( root, nt_name, &fd->nt_namelen );
    free( fd->unix_name );
    fd->closed->unix_name = fd->unix_name = get_unix_name( name, &is_link );
    /* for the client that chose the name */
    fd->closed->sysrun = name_ok ? sysrun_get_name_note( name ) : 0;
    if (fd->closed->sysrun == SYSRUN_FD_MACHINE)
        fd->closed->sysrun = fd->unix_name ? sysrun_check_name( fd->unix_name, fd->unix_fd ) : 0;
    free( name );
    if (!fd->unix_name)
        set_error( STATUS_NO_MEMORY );
    return;

failed:
    free( name );
}

struct completion *fd_get_completion( struct fd *fd, apc_param_t *p_key )
{
    *p_key = fd->comp_key;
    return fd->completion ? (struct completion *)grab_object( fd->completion ) : NULL;
}

void fd_copy_completion( struct fd *src, struct fd *dst )
{
    assert( !dst->completion );
    dst->completion = fd_get_completion( src, &dst->comp_key );
    dst->comp_flags = src->comp_flags;
}

/* flush a file buffers */
DECL_HANDLER(flush)
{
    struct fd *fd = get_unlimited_fd_obj( current->process, req->async.handle, 0 );
    struct async *async;

    if (!fd) return;

    if ((async = create_request_async( fd, &req->async, 0 )))
    {
        if (fd->fd_ops->flush) fd->fd_ops->flush( fd, async );
        else set_error( STATUS_OBJECT_TYPE_MISMATCH );
        reply->event = async_handoff( async, NULL, 1 );
        release_object( async );
    }
    release_object( fd );
}

/* query file info */
DECL_HANDLER(get_file_info)
{
    struct fd *fd = get_handle_fd_obj( current->process, req->handle, 0 );

    if (fd)
    {
        if (fd->fd_ops->get_file_info) fd->fd_ops->get_file_info( fd, req->handle, req->info_class );
        else set_error( STATUS_OBJECT_TYPE_MISMATCH );
        release_object( fd );
    }
}

static unsigned int get_set_info_class_access( unsigned int class )
{
    switch (class)
    {
        case FilePipeInformation: return FILE_WRITE_ATTRIBUTES;
        default: return 0;
    }
}

/* set file info */
DECL_HANDLER(set_file_info)
{
    struct fd *fd = get_unlimited_fd_obj( current->process, req->handle, get_set_info_class_access( req->info_class ));
    struct async *async;

    if (!fd) return;

    if ((async = create_request_async( fd, &req->async, 0 )))
    {
        if (fd->fd_ops->set_file_info) fd->fd_ops->set_file_info( fd, async, req->info_class );
        else set_error( STATUS_OBJECT_TYPE_MISMATCH );
        reply->wait = async_handoff( async, NULL, 1 );
        release_object( async );
    }
    release_object( fd );
}

/* query volume info */
DECL_HANDLER(get_volume_info)
{
    struct fd *fd = get_handle_fd_obj( current->process, req->handle, 0 );
    struct async *async;

    if (!fd) return;

    if ((async = create_request_async( fd, &req->async, 0 )))
    {
        if (fd->fd_ops->get_volume_info) fd->fd_ops->get_volume_info( fd, async, req->info_class );
        else set_error( STATUS_OBJECT_TYPE_MISMATCH );
        reply->wait = async_handoff( async, NULL, 1 );
        release_object( async );
    }
    release_object( fd );
}

/* B147: the quality of service of the open in progress (open_file_object's sqos), for a named pipe's client end */
unsigned int open_file_sqos;

/* open a file object */
DECL_HANDLER(open_file_object)
{
    struct object *obj, *result;
    struct object_params params = { .name = get_req_unicode_str(), .attr = req->attributes };
    struct fd *fd;
    struct async *async;

    if (req->rootdir && !(params.root = get_handle_obj( current->process, req->rootdir, 0, NULL ))) return;

    obj = open_named_object( &params );
    if (params.root) release_object( params.root );
    if (!obj) return;

    result = NULL;
    if (!obj->ops->open_file) set_error( STATUS_OBJECT_TYPE_MISMATCH );
    else
    {
        open_file_sqos = req->sqos;
        result = obj->ops->open_file( obj, req->access, req->sharing, req->options );
        open_file_sqos = 0;
    }
    if (result)
    {
        struct async_data async_data = {.user = req->async_user};

        reply->handle = alloc_handle( current->process, result, req->access, req->attributes );
        async_data.handle = reply->handle;

        if (reply->handle && (fd = get_obj_fd( result )))
        {
            if (fd->fd_ops->create && (async = create_request_async( fd, &async_data, 1 )))
            {
                fd->fd_ops->create( fd, async, req->access, req->sharing, req->options );
                reply->wait = async_handoff( async, NULL, 1 );
                release_object( async );
            }
            release_object( fd );
        }

        release_object( result );
    }
    release_object( obj );
}

/* get the Unix name from a file handle */
DECL_HANDLER(get_handle_unix_name)
{
    struct fd *fd;

    if ((fd = get_handle_fd_obj( current->process, req->handle, 0 )))
    {
        if (fd->unix_name)
        {
            data_size_t name_len = strlen( fd->unix_name );
            reply->name_len = name_len;
            if (name_len <= get_reply_max_size()) set_reply_data( fd->unix_name, name_len );
            else set_error( STATUS_BUFFER_OVERFLOW );
        }
        else set_error( STATUS_OBJECT_TYPE_MISMATCH );
        release_object( fd );
    }
}

/* get a Unix fd to access a file */
DECL_HANDLER(get_handle_fd)
{
    struct fd *fd;

    if ((fd = get_handle_fd_obj( current->process, req->handle, 0 )))
    {
        int unix_fd = get_unix_fd( fd );
        reply->cacheable = fd->cacheable;
        if (unix_fd != -1)
        {
            reply->type = fd->fd_ops->get_fd_type( fd );
            reply->options = fd->options;
            reply->access = get_handle_access( current->process, req->handle );
            send_client_fd( current->process, unix_fd, req->handle );
        }
        release_object( fd );
    }
}

/* perform a read on a file object */
DECL_HANDLER(read)
{
    struct fd *fd = get_handle_fd_obj( current->process, req->async.handle, FILE_READ_DATA );
    struct async *async;

    if (!fd) return;

    if ((async = create_request_async( fd, &req->async, 0 )))
    {
        if (fd->fd_ops->read) fd->fd_ops->read( fd, async, req->pos );
        else set_error( STATUS_OBJECT_TYPE_MISMATCH );
        reply->wait = async_handoff( async, NULL, 0 );
        reply->options = fd->options;
        release_object( async );
    }
    release_object( fd );
}

/* perform a write on a file object */
DECL_HANDLER(write)
{
    struct fd *fd = get_handle_fd_obj( current->process, req->async.handle, FILE_WRITE_DATA );
    struct async *async;

    if (!fd) return;

    if ((async = create_request_async( fd, &req->async, 0 )))
    {
        if (fd->fd_ops->write) fd->fd_ops->write( fd, async, req->pos );
        else set_error( STATUS_OBJECT_TYPE_MISMATCH );
        reply->wait = async_handoff( async, &reply->size, 0 );
        reply->options = fd->options;
        release_object( async );
    }
    release_object( fd );
}

/* perform an ioctl on a file */
DECL_HANDLER(ioctl)
{
    unsigned int access = (req->code >> 14) & (FILE_READ_DATA|FILE_WRITE_DATA);
    struct fd *fd;
    struct async *async;

    /* B369: these codes carry no access bits, but change the file's name; a confined token needs a right to change it */
    if ((req->code == FSCTL_SET_REPARSE_POINT || req->code == FSCTL_DELETE_REPARSE_POINT) && current_is_confined() &&
        !(get_handle_access( current->process, req->async.handle ) & (FILE_WRITE_DATA | FILE_WRITE_ATTRIBUTES)))
    {
        set_error( STATUS_ACCESS_DENIED );
        return;
    }
    if (!(fd = get_unlimited_fd_obj( current->process, req->async.handle, access ))) return;

    if ((async = create_request_async( fd, &req->async, 0 )))
    {
        if (fd->fd_ops->ioctl) fd->fd_ops->ioctl( fd, req->code, async );
        else set_error( STATUS_OBJECT_TYPE_MISMATCH );
        reply->wait = async_handoff( async, NULL, 0 );
        reply->options = fd->options;
        release_object( async );
    }
    release_object( fd );
}

/* create / reschedule an async I/O */
DECL_HANDLER(register_async)
{
    unsigned int access;
    struct async *async;
    struct fd *fd;

    switch(req->type)
    {
    case ASYNC_TYPE_READ:
        access = FILE_READ_DATA;
        break;
    case ASYNC_TYPE_WRITE:
        access = FILE_WRITE_DATA;
        break;
    default:
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }

    if ((fd = get_handle_fd_obj( current->process, req->async.handle, access )))
    {
        if (!fd->fd_ops->queue_async) set_error( STATUS_OBJECT_TYPE_MISMATCH );
        else if (get_unix_fd( fd ) != -1 && (async = create_async( fd, current, &req->async, NULL )))
        {
            fd->fd_ops->queue_async( fd, async, req->type, req->count );
            release_object( async );
        }
        release_object( fd );
    }
}

/* attach completion object to a fd */
DECL_HANDLER(set_completion_info)
{
    struct fd *fd = get_handle_fd_obj( current->process, req->handle, 0 );

    if (fd)
    {
        if (is_fd_overlapped( fd ) && !fd->completion)
        {
            fd->completion = get_completion_obj( current->process, req->chandle, IO_COMPLETION_MODIFY_STATE );
            fd->comp_key = req->ckey;
            set_fd_signaled( fd, 1 );
        }
        else set_error( STATUS_INVALID_PARAMETER );
        release_object( fd );
    }
}

/* push new completion msg into a completion queue attached to the fd */
DECL_HANDLER(add_fd_completion)
{
    struct fd *fd = get_handle_fd_obj( current->process, req->handle, 0 );
    if (fd)
    {
        if (fd->completion && (req->async || !(fd->comp_flags & FILE_SKIP_COMPLETION_PORT_ON_SUCCESS)))
            add_completion( fd->completion, fd->comp_key, req->cvalue, req->status, req->information, NULL );
        release_object( fd );
    }
}

/* set fd disposition information */
DECL_HANDLER(set_fd_disp_info)
{
    struct fd *fd = get_handle_fd_obj( current->process, req->handle, DELETE );
    if (fd)
    {
        set_fd_disposition( fd, req->flags );
        release_object( fd );
    }
}

/* set fd name information */
DECL_HANDLER(set_fd_name_info)
{
    struct fd *fd, *root_fd = NULL;
    struct unicode_str nt_name;

    if (req->namelen > get_req_data_size())
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }
    nt_name.str = get_req_data();
    nt_name.len = (req->namelen / sizeof(WCHAR)) * sizeof(WCHAR);

    if (req->rootdir)
    {
        struct dir *root;

        if (!(root = get_dir_obj( current->process, req->rootdir, 0 ))) return;
        root_fd = get_obj_fd( (struct object *)root );
        release_object( root );
        if (!root_fd) return;
    }

    /* B369: a rename needs DELETE on the handle, as on Windows; for a confined token so far (docs/SANDBOX_STEP_B.md) */
    if (!req->link && current_is_confined() && !(get_handle_access( current->process, req->handle ) & DELETE))
        set_error( STATUS_ACCESS_DENIED );
    else if ((fd = get_unlimited_fd_obj( current->process, req->handle, 0 )))
    {
        struct stat st;

        /* step 3: a hard link by a program of low integrity to a file whose label it may not write: refused, as on Windows
         * 11 (measured), since by its new name in a Low folder the file would seem to be the folder's */
        if (req->link && current_is_confined() && fd->unix_fd != -1 && !fstat( fd->unix_fd, &st ) &&
            (confined_label_denied( fd->unix_fd, &st ) & FILE_WRITE_ATTRIBUTES))
            set_error( STATUS_ACCESS_DENIED );
        else set_fd_name( fd, root_fd, (const char *)get_req_data() + req->namelen,
                          get_req_data_size() - req->namelen, nt_name, req->link, req->flags );
        release_object( fd );
    }
    if (root_fd) release_object( root_fd );
}

DECL_HANDLER(unmount_device)
{
    unmount_device( req->dev );
}

/* WineExplorer B369 step 3 (docs/STORED_FILE_DESCRIPTORS.md, known folders): wineboot at each logon for the profile,
 * CreateAppContainerProfile for a new package. Labels only folders of this server's user that it reaches without links
 * (stored_sd_low_folders), what any unconfined program of the user may do with SetSecurity; never for a confined token */
DECL_HANDLER(set_low_folders)
{
    struct fd *fd;
    int dir;

    if (current_is_confined())
    {
        set_error( STATUS_ACCESS_DENIED );
        return;
    }
    if (!(fd = get_handle_fd_obj( current->process, req->handle, 0 ))) return;
    if (fd->unix_fd == -1 || (dir = openat( fd->unix_fd, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC )) == -1)
        set_error( STATUS_OBJECT_TYPE_MISMATCH );
    else
    {
        stored_sd_low_folders( dir, req->package );
        close( dir );
    }
    release_object( fd );
}
