/*
 * WineExplorer system tier (session 0): shared definitions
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

/* Session 0 is a wineserver started with --session0 that holds the machine registry for every session
 * (docs/SYSTEM_TIER_DESIGN.md, docs/SYSTEM_TIER_WORK_ORDERS.md). A program gets a registry channel from its own
 * server (request get_registry_channel); that server connects to session 0's socket and hands it one end of a
 * socket pair together with a description of the program's token. Session 0 serves the other end as a
 * registry-only client with that token. */

#ifndef __WINE_WINE_WEX_SESSION0_H
#define __WINE_WINE_WEX_SESSION0_H

/* the link message from a user's server to session 0: header, then the token description; SCM_RIGHTS carries
 * the channel. Session 0 answers with a reply. One message per connection. */
#define WEX_SESSION0_MAGIC    0x30535857  /* "WXS0" */
#define WEX_SESSION0_VERSION  19  /* 10: X5; 11: B164, PIPE carries the opener's access; 12: X1; 13: B84, the
                                   * elevation policy in the SESSION_ID reply; 14: B104, PIPE carries the
                                   * opener's quality of service; 15: B216, LAUNCH; 16: B241, ROOT_LAUNCH;
                                   * 17: B284, PIPE_OPEN and PIPE_WAIT X calls from session 0;
                                   * 18: BXSRV-23, read acknowledgements on the pipe bridge;
                                   * 19: BGFX-108, the screens' modes are in WEX_SESSION_MACHINE_KEYS (two sides
                                   * with different lists look for them in different servers).
                                   * It rises when something that exists changes: session 0 then refuses the servers
                                   * of an update's logged on users, and their sessions end. A new X call at the end
                                   * leaves it alone: an older server answers STATUS_NOT_SUPPORTED, which the caller
                                   * must take for "not now" (BXSRV-12's PROTECT) */
#define WEX_SESSION0_MAX_MSG  65536

struct wex_session0_request
{
    unsigned int magic;
    unsigned int version;
    unsigned int desc_size;   /* size of the token description that follows */
    unsigned int type;        /* WEX_SESSION0_* below */
    union                     /* the last field, by type (one word on the wire whatever its name) */
    {
        unsigned int machine;     /* CHANNEL: the program's machine (IMAGE_FILE_MACHINE_*): its registry view */
        unsigned int saved;       /* HIVE_SAVED: 1 written, 0 not */
        unsigned int name_size;   /* PIPE, PIPE_WAIT: the size in bytes of the pipe name after the description */
        unsigned int session_id;  /* SESSION_ID: the id the server asks for (0: any) */
        unsigned int block;       /* BLOCK: the block of ids the server asks for again (0: a new one) */
        unsigned int launch_use;  /* ROOT_LAUNCH: WEX_LAUNCH_ONE_USE or WEX_LAUNCH_MULTI_USE */
        unsigned int unused;      /* USER_HIVE, HIVE_UNLOAD: 0 */
    };
};

/* Message types. CHANNEL: the program's registry channel in SCM_RIGHTS; one message, then the link closes.
 * USER_HIVE (T4a): a user's server hands session 0 a copy of its user.reg (SCM_RIGHTS: a memory file sealed
 * against writes and size changes; none for a new hive) to hold under \Registry\User\<SID of the described
 * token>; the link stays open: session 0 sends HIVE_SAVE messages (the whole hive in a memory file, SCM_RIGHTS)
 * for that server to write, the server answers each with HIVE_SAVED (machine: 1 written, 0 not; a hive that was
 * not written is sent again), and the server sends HIVE_UNLOAD at its exit, answered by a last HIVE_SAVE when
 * there are changes and a reply. */
#define WEX_SESSION0_CHANNEL      0
#define WEX_SESSION0_USER_HIVE    1
#define WEX_SESSION0_HIVE_SAVE    2
#define WEX_SESSION0_HIVE_UNLOAD  3
/* SESSION_ID (T6.1): a user's server asks for its session id at start; session 0 gives each logon its own. The
 * link then stays open as the session link (T6.2): session 0 sends orders on it (wex_session0_order) and the
 * server answers each (wex_session0_order_reply). The server accepts orders only on the link it opened itself
 * to the configured socket, after it checked with SO_PEERCRED that session 0's account and the system group
 * serve that socket; it checks every link to session 0 the same way. */
#define WEX_SESSION0_SESSION_ID   4
#define WEX_SESSION0_HIVE_SAVED   5
/* PIPE (T5.2): a program of the session opens a pipe of session 0 (\pipe\WexSession0\<name> in the session). The
 * token description is followed by the pipe's name (machine: its size in bytes, UTF-16) and, since version 7, the
 * opener's process id (4 bytes; 0: none, as PIPE_WAIT has none) and, since version 11, the opener's access as it
 * asked (4 bytes, B164; the reply's value: what session 0 granted) and, since version 14, the opener's quality of
 * service (4 bytes, B104: OPEN_SQOS_* of open_file_object; other bits are refused); SCM_RIGHTS: one end of
 * a stream socket, on which session 0 joins the pipe (each message: a 4-byte length, then the data). One
 * message, then the link closes. */
#define WEX_SESSION0_PIPE         6
/* PIPE_WAIT: a program of the session waits for a pipe of session 0 (FSCTL_PIPE_WAIT); the same message as PIPE,
 * without a socket. The status says whether session 0 has the pipe; no instance is taken. */
#define WEX_SESSION0_PIPE_WAIT    7
/* BLOCK (R6, docs/SESSION0_PROCESS_IDS.md): a linked server asks for a block of process and thread ids, a new one
 * (block 0) or one it held before session 0 restarted; the reply's value is the block (WEX_ID_BLOCK_SIZE indices
 * from block * WEX_ID_BLOCK_SIZE; ids are indices * 4). Session 0 gives a block to one live server at a time, so
 * the ids of different servers never meet. No token description, no descriptor. */
#define WEX_SESSION0_BLOCK        8
#define WEX_ID_BLOCK_SIZE         4096
/* B241: root's request for a launch capability (wex-s0-run): no description, no descriptor; launch_use
 * WEX_LAUNCH_ONE_USE, or WEX_LAUNCH_MULTI_USE for a Unix program and its descendants (wex-s0-run --unix);
 * the reply carries the capability's descriptor in SCM_RIGHTS when its status is 0. Root only. A program started
 * with the descriptor in WINE_S0_LAUNCH_FD connects through it (docs/SESSION0_LAUNCH_CAPABILITY.md) */
#define WEX_SESSION0_ROOT_LAUNCH  9
#define WEX_LAUNCH_ONE_USE        0
#define WEX_LAUNCH_MULTI_USE      1
#define WEX_ID_BLOCK_COUNT        4096  /* indices below 2^24: ids below 2^26, as on Windows */

/* orders */
#define WEX_SESSION0_ORDER_PING   1   /* answered with the server's session id */

struct wex_session0_order
{
    unsigned int magic;
    unsigned int order;       /* WEX_SESSION0_ORDER_* */
    unsigned int serial;      /* repeated in the answer */
    unsigned int arg;
};

struct wex_session0_order_reply
{
    unsigned int magic;
    unsigned int serial;
    unsigned int status;      /* NTSTATUS; STATUS_NOT_SUPPORTED for an order the server does not know */
    unsigned int value;
};

/* X frames (version 9, docs/SESSION0_CROSS_SERVER.md, M0 and its X0 appendix): the cross-server protocol on the
 * session link, in both directions, beside the orders. A frame is a header, a body by type and, for OPEN, the
 * caller's token description and the name; size counts all of it and is at most WEX_SESSION0_MAX_MSG. A request
 * carries the sender's call number, its reply the same number and the type with WEX_X_REPLY. Replies come in any
 * order. */
#define WEX_X_MAGIC           0x58305857  /* "WX0X" */

#define WEX_X_HELLO           1   /* each side once: struct wex_x_hello; no reply */
#define WEX_X_OPEN            2   /* holder to owner: struct wex_x_open, description, name; reply: ref, wex_x_granted */
#define WEX_X_QUERY           3   /* reply: wex_x_granted */
#define WEX_X_RELEASE         4   /* idempotent: always success */
#define WEX_X_SUBSCRIBE       5   /* arms the subscription of ref */
#define WEX_X_CANCEL          6   /* idempotent: ends the subscription */
#define WEX_X_TRY             7   /* success (acquired) or STATUS_TIMEOUT; re-arms the subscription; never cancelled */
#define WEX_X_NOTICE          8   /* owner to holder: ref is ready (one per arming); no reply */
#define WEX_X_PING            9   /* the body comes back */
#define WEX_X_INFO            10  /* holder to owner: struct wex_x_info_req; reply: the kind's information (X3:
                                   * struct wex_x_process_info, then the image name) */
#define WEX_X_READ            11  /* X4: struct wex_x_read_req; reply: the bytes (at most WEX_X_MAX_READ) */
#define WEX_X_TOKEN           12  /* X4: struct wex_x_token_req; reply: struct wex_x_token_reply, the description */
#define WEX_X_SYNC            13  /* X1: struct wex_x_sync_req on an event, mutex or semaphore; reply: wex_x_sync_reply */
#define WEX_X_WAIT            14  /* X1: struct wex_x_wait_req, then count references; reply (when satisfied or
                                   * cancelled): the wait's status (index, STATUS_ABANDONED_WAIT_0 + index, or
                                   * STATUS_CANCELLED after a CANCEL whose ref is the WAIT's call number) */
#define WEX_X_ACK             15  /* X1: holder to owner, no body, no reply: only the low-water mark in status */
#define WEX_X_LAUNCH          16  /* B216 step 2: session 0 to a user's server: struct wex_x_launch_req, the caller's
                                   * description, then the image path, command line and directory (WCHARs); started
                                   * suspended by the session's service manager. Reply: a reference to the process
                                   * (as an OPEN of WEX_X_KIND_PROCESS: struct wex_x_granted), struct wex_x_launch_reply */
#define WEX_X_LAUNCH_CTL      17  /* B216 step 2: session 0 to a user's server: struct wex_x_launch_ctl (resume the
                                   * launch, or end it while it never ran); reply: status */
#define WEX_X_DUP             18  /* BWO-12: session 0 to a user's server: struct wex_x_dup_req on a process reference
                                   * (PROCESS_DUP_HANDLE); reply: struct wex_x_dup_reply and, for a file, its descriptor
                                   * re-opened for the rights given, for an event a new reference in the reply's
                                   * header (an owner without the frame answers
                                   * STATUS_NOT_SUPPORTED, so the version stays) */
#define WEX_X_PIPE_WAIT       19  /* B284: session 0 to a user's server: the name of an lrpc\ pipe (WCHARs); reply:
                                   * status only (success: the server has the name; no instance is taken) */
#define WEX_X_PIPE_OPEN       20  /* B284: session 0 to a user's server: struct wex_x_pipe_open, the session 0 caller's
                                   * description, then the name (WCHARs); reply: struct wex_x_pipe_open_reply and one
                                   * descriptor, session 0's end of a stream socket joined to a listening instance */
#define WEX_X_PROTECT         21  /* BXSRV-12 (docs/DPAPI_SECRETS.md 4.2, 4.3): struct wex_x_protect_req, then for the
                                   * user scope the SID; a user's server asks session 0 for the machine's key, session 0
                                   * asks a user's server for that user's key; reply: struct wex_x_protect_reply */
#define WEX_X_LAST_TYPE       21  /* a new type goes into session0_x.c's x_type_desc too (checked at compile time) */
#define WEX_X_REPLY           0x80000000

/* OPEN kinds; the lab build has its counter */
#define WEX_X_KIND_GLOBAL     1           /* X5 (M1): a name in session 0's \BaseNamedObjects; the "name" is a struct
                                           * wex_x_global_open, the name, then a creation's descriptor */
#define WEX_X_KIND_PROCESS    2           /* X3 (M3): the name is a process id (unsigned int); session 0 callers only */

/* B216 step 2 (docs/SESSION0_USER_LAUNCH.md): a service of session 0 starts a process in a linked session */
#define WEX_LAUNCH_SUSPENDED  1     /* the caller asked for CREATE_SUSPENDED: it resumes the thread itself */
#define WEX_LAUNCH_NO_WINDOW  2     /* CREATE_NO_WINDOW: no console window */
/* new_process's wex_launch, in a user's server: the registered launcher starts a queued launch; the reply gives the
 * child's Unix environment (the session's view, never the launcher's) */
#define WEX_LAUNCH_SESSION_CHILD 0x100
/* the process attribute the launcher passes to NtCreateUserProcess: the launch's id (PS_ATTRIBUTE_INPUT, Value) */
#define WEX_PS_ATTRIBUTE_LAUNCH_ID (0x7f01 | 0x20000)
struct wex_x_launch_req
{
    unsigned int       flags;       /* WEX_LAUNCH_* */
    unsigned int       show;        /* STARTUPINFO's wShowWindow, with STARTF_USESHOWWINDOW in show_set */
    unsigned int       show_set;
    unsigned int       caller_pid;  /* the service's process in session 0 (audit) */
    unsigned long long file_id;     /* the image's file index as session 0 sees it (st_ino); 0: not known */
    unsigned long long file_size;   /* the image's size as session 0 sees it */
    unsigned long long file_dev;    /* the image's device (st_dev) as session 0 sees it */
    unsigned int       image_len;   /* bytes of the image's Windows path (after the description) */
    unsigned int       cmdline_len; /* bytes of the command line */
    unsigned int       cwd_len;     /* bytes of the working directory asked for (a hint), or 0 */
    unsigned int       reserved;
};
struct wex_x_launch_reply
{
    unsigned int       pid;
    unsigned int       tid;
};
#define WEX_LAUNCH_RESUME     1     /* the process runs (its first thread is resumed) */
#define WEX_LAUNCH_END        2     /* the launch never ran and every handle to it in session 0 is closed (A1) */
struct wex_x_launch_ctl
{
    unsigned int       op;          /* WEX_LAUNCH_* */
    unsigned int       pid;
};

/* B284 (docs/SESSION0_REVERSE_PIPES.md): session 0 opens an ncalrpc endpoint of a linked session's server */
struct wex_x_pipe_open
{
    unsigned int       access;      /* as the opener asked (B164) */
    unsigned int       sqos;        /* the opener's quality of service (B104, OPEN_SQOS_*) */
    unsigned int       client_pid;  /* the opener's process in session 0 */
    unsigned int       name_len;    /* bytes of the name after the description */
};
struct wex_x_pipe_open_reply
{
    unsigned int       granted;     /* what the user's server granted (pipe_client_check) */
    unsigned int       server_session; /* the server end's session (GetNamedPipeServerSessionId in session 0) */
};

/* BXSRV-12: the key of a CryptProtectData blob from another server; only a derived key ever crosses, never a secret */
struct wex_x_protect_req
{
    unsigned int       scope;       /* WEX_PROTECT_SCOPE_* */
    unsigned int       flags;       /* WEX_PROTECT_NEW: make the secret if there is none (id is then ignored) */
    unsigned char      id[16];      /* the blob's secret id */
    unsigned char      salt[16];    /* the blob's salt (drawn by the asking server for a new blob) */
};
struct wex_x_protect_reply
{
    unsigned char      key[32];
    unsigned char      id[16];
    unsigned char      salt[16];    /* the request's */
};

/* X5 (M1, C1): the object types of WEX_X_KIND_GLOBAL, each one entry of the routing's table */
#define WEX_X_TYPE_SECTION    1
#define WEX_X_TYPE_EVENT      2           /* X1 */
#define WEX_X_TYPE_MUTEX      3
#define WEX_X_TYPE_SEMAPHORE  4

#define WEX_X_GLOBAL_OPEN     0           /* open an existing object */
#define WEX_X_GLOBAL_CREATE   1           /* create, or open the existing one (create-or-open, as Windows does) */

struct wex_x_global_open
{
    unsigned int       type;        /* WEX_X_TYPE_* */
    unsigned int       disposition; /* WEX_X_GLOBAL_* */
    unsigned int       attributes;  /* the object attributes' flags (OBJ_CASE_INSENSITIVE, OBJ_OPENIF) */
    unsigned int       name_len;    /* bytes of the name (relative to \BaseNamedObjects) after this */
    unsigned int       sd_len;      /* a creation's security descriptor after the name, or 0 */
    unsigned int       protect;     /* WEX_X_TYPE_SECTION, a creation: the page protection */
    unsigned int       sec_flags;   /* WEX_X_TYPE_SECTION, a creation: SEC_COMMIT or SEC_RESERVE */
    unsigned int       sync_init;   /* X1, a creation: an event's WEX_X_EVENT_* flags; a mutex's owning thread id (0:
                                     * not owned); a semaphore's initial count */
    unsigned long long size;        /* WEX_X_TYPE_SECTION, a creation: the size; WEX_X_TYPE_SEMAPHORE: the maximum */
};
/* X1: the reply body of an event's, mutex's or semaphore's OPEN, after struct wex_x_granted (no descriptor) */
struct wex_x_sync_info
{
    unsigned int       created;     /* 1: this open created it; 0: it existed (ERROR_ALREADY_EXISTS for a creation) */
    unsigned int       reserved;
};
#define WEX_X_EVENT_SIGNALED  1
#define WEX_X_EVENT_MANUAL    2

/* X1: an operation on an event, mutex or semaphore reference; tid is the calling thread (a mutex's owner identity
 * with the link's peer, checked against the peer's id leases) */
#define WEX_X_SYNC_SET        1
#define WEX_X_SYNC_RESET      2
#define WEX_X_SYNC_PULSE      3
#define WEX_X_SYNC_RELEASE_MUTEX     4
#define WEX_X_SYNC_RELEASE_SEMAPHORE 5   /* arg: the count */
#define WEX_X_SYNC_QUERY      6
#define WEX_X_SYNC_ABANDON    7          /* the holder's thread tid ended: its mutexes are abandoned */
struct wex_x_sync_req
{
    unsigned int       op;
    unsigned int       arg;
    unsigned int       tid;
    unsigned int       reserved;
};
struct wex_x_sync_reply
{
    unsigned int       prev;        /* the previous state (events) or count (mutex recursion, semaphore) */
    unsigned int       max;         /* QUERY: a semaphore's maximum; an event's WEX_X_EVENT_MANUAL */
    unsigned int       owned;       /* QUERY of a mutex: owned by the caller's identity */
    unsigned int       abandoned;   /* QUERY of a mutex */
};

/* X1: a wait on references of one owner; refs[count] follow */
#define WEX_X_WAIT_ALL        1
struct wex_x_wait_req
{
    unsigned int       flags;       /* WEX_X_WAIT_ALL */
    unsigned int       count;       /* 1..64 */
    unsigned int       tid;         /* the waiting thread (a mutex's owner identity) */
    unsigned int       reserved;
};
/* X1: the body of a CANCEL of a pending WAIT (a CANCEL without a body ends a subscription) */
#define WEX_X_CANCEL_THREAD_GONE 1  /* the waiting thread ended: a grant already decided is given back by session 0 */
#define WEX_X_CANCEL_GIVE_BACK   1  /* the same for a mixed wait that a local object ended (step 5) */
struct wex_x_wait_cancel
{
    unsigned int       call;        /* the WAIT's call number */
    unsigned int       flags;       /* WEX_X_CANCEL_* */
};
/* X1 caps (C2): pending waits are not in the in-flight budget */
#define WEX_X_MAX_WAITS_PEER     1024
#define WEX_X_MAX_WAITS_ACCOUNT  4096
#define WEX_X_MAX_WAIT_OBJECTS   16384

/* X5: the reply body of a section OPEN, after struct wex_x_granted; the reply carries exactly one descriptor
 * (SCM_RIGHTS): the backing (memfd, sealed), read-only for a reference without SECTION_MAP_WRITE */
struct wex_x_section_info
{
    unsigned long long size;        /* the section's size (page-rounded, the backing's) */
    unsigned int       flags;       /* SEC_* (SEC_COMMIT: a SEC_RESERVE section is committed whole) */
    unsigned int       created;     /* 1: this open created it; 0: it existed (ERROR_ALREADY_EXISTS) */
};
#define WEX_X_KIND_LAB        0x7f000001

/* caps on what is in flight (per account of the holder; requests per link) */
#define WEX_X_MAX_REFS        16384
#define WEX_X_MAX_SUBS        4096
#define WEX_X_MAX_INFLIGHT    256
#define WEX_X_MAX_QUEUED      (4 * 1024 * 1024)
/* how long an owner keeps the references of a peer whose link is lost while its process lives, in seconds */
#define WEX_X_LOST_SECONDS    120

struct wex_x_header
{
    unsigned int       magic;      /* WEX_X_MAGIC */
    unsigned int       size;       /* the whole frame, header included */
    unsigned int       type;       /* WEX_X_*, with WEX_X_REPLY in a reply */
    unsigned int       call;       /* the sender's call number, repeated in the reply; 0 in HELLO and NOTICE */
    unsigned int       status;     /* replies: NTSTATUS; requests: 0 */
    unsigned int       desc_size;  /* OPEN: the size of the token description after the body */
    unsigned long long ref;        /* the reference the frame is about, or 0 */
};

/* a server's identity: it changes when the server restarts, never when a link does */
struct wex_x_epoch
{
    unsigned long long nonce;      /* random, from the server's start */
    unsigned long long start;      /* the process's start time (/proc/<pid>/stat, clock ticks since boot) */
    unsigned int       pid;
    unsigned int       reserved;
};

struct wex_x_hello
{
    struct wex_x_epoch epoch;
    unsigned int       connection; /* session 0: its number for this connection; a user's server: 0 */
    unsigned int       session;    /* session 0: the link's session; a user's server: its own */
    unsigned long long peer_nonce; /* the nonce of the epoch the sender still keeps for the connecting server, or 0:
                                    * when it is not the receiver's own, the sender started fresh (it dropped the
                                    * peer), and the receiver ends its side of that peer too */
};

struct wex_x_open
{
    unsigned int       kind;       /* WEX_X_KIND_* */
    unsigned int       access;     /* desired access */
    unsigned int       name_size;  /* bytes of the name after the description */
    unsigned int       reserved;
};

struct wex_x_granted
{
    unsigned int       access;     /* the rights the owner granted (information: the owner decides) */
    unsigned int       ready;      /* QUERY: the object is ready (signaled) now */
};

struct wex_x_info_req
{
    unsigned int       info_class; /* X3: the ProcessInformationClass asked for (the owner's FIXME names it) */
    unsigned int       reserved;
};

/* the operations of session 0's request x_process_call (server/protocol.def) */
#define WEX_PCALL_OPEN        0   /* open_process's own remote branch (X3) */
#define WEX_PCALL_READ        1   /* NtReadVirtualMemory (X4) */
#define WEX_PCALL_TOKEN       2   /* NtOpenProcessTokenEx (X4) */
#define WEX_PCALL_LAUNCH      3   /* B216 step 2: a process started in a linked session (new_process, session 0) */
#define WEX_PCALL_DUP         4   /* BWO-12: NtDuplicateObject out of a session's process into the caller (addr: the
                                   * handle value, size: the options) */

/* X4: a read of a process's memory (PROCESS_VM_READ in the reference): at most WEX_X_MAX_READ bytes a request, so the
 * reply stays in one frame; larger reads are split by the holder */
#define WEX_X_MAX_READ        (60 * 1024)
struct wex_x_read_req
{
    unsigned long long addr;
    unsigned int       size;
    unsigned int       reserved;
};

/* X4: a process's token, towards session 0 only: the access the caller asks for on the token */
struct wex_x_token_req
{
    unsigned int       access;
    unsigned int       reserved;
};

struct wex_x_token_reply
{
    unsigned int       granted;    /* the rights the owner's check of the token's descriptor gave */
    unsigned int       reserved;
};

/* BWO-12: a handle of the process duplicated into session 0: a disk file (its descriptor comes with the reply) or an
 * event (the reply's header names a new reference of the owner's for it, with the rights given: session 0 holds a
 * stand-in and uses WEX_X_SYNC, WEX_X_WAIT and WEX_X_RELEASE on it, as X1 does for its own events the other way) */
#define WEX_X_DUP_FILE        1
#define WEX_X_DUP_EVENT       2
/* BWO-13: without DUPLICATE_SAME_ACCESS the request carries, after this struct, the description of session 0's caller
 * (its thread's token if impersonating, else its process's: caller_size bytes) and, when the thread impersonates, of
 * session 0's process (the destination: the rest of the header's desc_size). A request for more than the source
 * handle holds is checked against the object's descriptor for both, as duplicate_handle does in one server. */
struct wex_x_dup_req
{
    unsigned long long handle;     /* the handle value in the owner's process */
    unsigned int       access;     /* asked for (generic rights mapped by the owner), unless DUPLICATE_SAME_ACCESS */
    unsigned int       options;    /* DUPLICATE_SAME_ACCESS or 0 */
    unsigned int       caller_size; /* BWO-13: the caller's description's size (0 with DUPLICATE_SAME_ACCESS) */
    unsigned int       reserved;
};

struct wex_x_dup_reply
{
    unsigned int       granted;    /* the source handle's access, or the request (BWO-13: checked if it grows it) */
    unsigned int       type;       /* WEX_X_DUP_* */
    unsigned int       sharing;    /* the file's sharing (information) */
    unsigned int       reserved;
};

/* X3: what the owner of a process says about it (get_process_info's fields), then image_len bytes of its image's NT
 * name. Taken at the open and again at the death notice; the holder answers its queries from it. */
struct wex_x_process_info
{
    unsigned long long affinity;
    unsigned long long peb;
    long long          start_time;
    long long          end_time;      /* 0 while it runs */
    unsigned int       pid;
    unsigned int       ppid;
    unsigned int       exit_code;
    unsigned int       session_id;
    int                priority;
    int                base_priority;
    int                disable_boost;
    unsigned short     machine;
    unsigned short     running;       /* it has threads left */
    unsigned int       image_len;
    unsigned int       reserved;
};

struct wex_session0_reply
{
    unsigned int magic;
    unsigned int status;      /* NTSTATUS */
    unsigned int value;       /* SESSION_ID: the session id */
    unsigned int flags;       /* SESSION_ID: WEX_SESSION0_ELEVATION_ENFORCED or 0; PIPE: the id of the process that
                               * made the server end (an id of session 0's); 0 in every other reply */
};

/* B84, B115: session 0 fixes the elevation switch (HKLM\Software\Wine\Elevation, Helper) when it starts; a user's
 * server takes that value when it registers and keeps it for its life (docs/ELEVATION_SWITCH_DESIGN.md) */
#define WEX_SESSION0_ELEVATION_ENFORCED 0x1

/* session 0 to a user's server on a hive link */
struct wex_session0_hive_save
{
    unsigned int magic;
    unsigned int type;        /* WEX_SESSION0_HIVE_SAVE */
    unsigned int reserved;    /* the same size as a reply */
    unsigned int reserved2;
};

/* the hive link reads a save into a reply buffer and drops any frame of another size (hive_link_receive) */
typedef char wex_session0_hive_save_size_check[sizeof(struct wex_session0_hive_save) ==
                                               sizeof(struct wex_session0_reply) ? 1 : -1];

/* T4a: what a user's server answers about its user's hive (get_registry_channel, get_session0_user_hive). With
 * NOT_YET the reply has a SID when session 0 has had the hive before: the copy here is old then, and the hive's names
 * stay session 0's. */
#define WEX_USER_HIVE_NOT_YET 0   /* session 0 does not have it now; ask again */
#define WEX_USER_HIVE_HELD    1   /* session 0 has it */
#define WEX_USER_HIVE_NEVER   2   /* this server keeps it for its life */

/* Keys that stay in each session's own server: per-session state that differs between sessions (devices,
 * display, drive and port mappings, computer name state, the service manager's instance counter, Safe Mode's
 * SafeBoot\Option, which each session's wineboot writes from the boot mode, the volatile hardware tree).
 * Hardware Profiles\Current\System has the modes of the screens (win32u), which are found by the graphics device: a component's
 * installer with a virtual screen of its own, in session 0, gave every session its 1024x768, and a taskbar below that had no
 * surface to draw on any more (BGFX-108). Its neighbour Software\Fonts has the DPI, which lasts, and is the machine's.
 * ProfileList is not one of them: a profile is the machine's, and one registered later must be seen at once (B302).
 * Paths relative to \Registry\Machine and \Registry\User\.Default; a key matches
 * when its path equals an entry or continues it with a backslash (wex_session_key_match). Compared without regard
 * to case.
 *
 * ntdll opens these keys in the program's own server instead of session 0 (routing). The server's copy of the
 * machine hives keeps them and is never written: only session 0 writes the machine hives (R4 of
 * docs/SESSION0_SPLIT_REVIEW.md retired the merge of a shared hive file, which used this list too). */
#define WEX_SESSION_MACHINE_KEYS \
    "Hardware", \
    "System\\ControlSet001\\Enum", \
    "System\\CurrentControlSet\\Enum", \
    "System\\ControlSet001\\Control\\Class", \
    "System\\CurrentControlSet\\Control\\Class", \
    "System\\ControlSet001\\Control\\Video", \
    "System\\CurrentControlSet\\Control\\Video", \
    "System\\ControlSet001\\Hardware Profiles\\Current\\System", \
    "System\\CurrentControlSet\\Hardware Profiles\\Current\\System", \
    "System\\ControlSet001\\Control\\DeviceClasses", \
    "System\\CurrentControlSet\\Control\\DeviceClasses", \
    "System\\ControlSet001\\Control\\Print", \
    "System\\CurrentControlSet\\Control\\Print", \
    "System\\ControlSet001\\Control\\ComputerName", \
    "System\\CurrentControlSet\\Control\\ComputerName", \
    "System\\ControlSet001\\Control\\ServiceCurrent", \
    "System\\CurrentControlSet\\Control\\ServiceCurrent", \
    "System\\ControlSet001\\Control\\SafeBoot\\Option", \
    "System\\CurrentControlSet\\Control\\SafeBoot\\Option", \
    "System\\ControlSet001\\Services\\Tcpip\\Parameters", \
    "System\\CurrentControlSet\\Services\\Tcpip\\Parameters", \
    "Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Shell Folders", \
    "Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\User Shell Folders", \
    "Software\\Wine\\Drives", \
    "Software\\Wine\\Ports", \
    "Software\\Wow6432Node\\Wine\\Ports"

#define WEX_SESSION_DEFAULT_USER_KEYS \
    "Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Shell Folders", \
    "Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\User Shell Folders"

/* the number of characters of path (count characters) that an ASCII prefix matches, when the match ends with the
 * path or at a backslash; 0 when it does not match. Without regard to case (ASCII letters). Several backslashes are one, as for
 * the server: win32u has two in the paths of its screens, which were written to one server and read from the other (BGFX-108). */
static inline unsigned int wex_session_key_match( const WCHAR *path, unsigned int count, const char *prefix )
{
    unsigned int i, pos = 0;

    if (prefix[0] != '\\') while (pos < count && path[pos] == '\\') pos++;
    for (i = 0; prefix[i]; i++)
    {
        WCHAR ch = pos < count ? path[pos++] : 0;
        unsigned char p = prefix[i];
        if (ch >= 'A' && ch <= 'Z') ch += 'a' - 'A';
        if (p >= 'A' && p <= 'Z') p += 'a' - 'A';
        if (ch != p) return 0;
        if (p == '\\') while (pos < count && path[pos] == '\\') pos++;
    }
    return (count == pos || path[pos] == '\\') ? pos : 0;
}

#endif /* __WINE_WINE_WEX_SESSION0_H */
