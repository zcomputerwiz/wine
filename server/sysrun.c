/*
 * Server side of the wexsys system role: effective group handling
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

/*
 * The setgid launcher wex-sysrun starts the server with effective and saved group = the system group (wexsys)
 * and the user's own real group. The server drops the effective group to the real one at once and keeps wexsys
 * only as the saved group, so that Unix files opened on behalf of a client are opened with the user's rights.
 * It raises the effective group again only
 *  - around the load and save of the machine registry hives, and
 *  - for opening, creating, renaming and unlinking Unix paths that a client requests, if that client itself runs
 *    with the system group (struct process::peer_gid: SO_PEERCRED at connect time, a child has its maker's) and the path
 *    leads into the machine root without a link that a user could have made (BXSRV-37, find_place).
 * Without this a client with limited rights could make the server write the machine root for it.
 *
 * It also gives the server the account of elevated programs' files (admins_user, BXSRV-25) as effective and saved user.
 * The server makes the user its effective one at once, too, and keeps the account as the saved one only.
 */

#include "config.h"

#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/uio.h>
#ifdef HAVE_SYS_VFS_H
#include <sys/vfs.h>
#endif
#include <unistd.h>
#ifdef HAVE_SYS_PRCTL_H
# include <sys/prctl.h>
#endif
#ifdef __linux__
# include <sys/fsuid.h>
# include <sys/syscall.h>
#endif

#include "ntstatus.h"
#include "windef.h"
#include "winternl.h"

#include "object.h"
#include "process.h"
#include "request.h"
#include "thread.h"
#include "sysrun.h"
#include "wine/wex_sysrun_conf.h"
#include "security.h"
#include "file.h"
#include "handle.h"
#include "session0.h"
#include "wex_e1lab.h"

int sysrun_active;
static gid_t system_gid, user_gid;
static uid_t user_uid, admins_uid = -1;
static char machine_root[PATH_MAX];
static int is_raised;  /* the effective group is the system group now */

/* A non-dumpable process stays so: a credential change may set the flag to fs.suid_dumpable, which an
 * administrator can have at 1 or 2. */
static void set_not_dumpable(void)
{
#if defined(__linux__) && defined(HAVE_SYS_PRCTL_H)
    prctl( PR_SET_DUMPABLE, 0, 0, 0, 0 );
#endif
}

/* seteuid (when uid is not -1) and setegid, then not dumpable again, with every signal held in between (B106): the
 * credential change sets the flag to fs.suid_dumpable, and with 1 the user, who may signal this server, could time a
 * SIGQUIT into that window and get a core of it. A signal sent meanwhile is delivered once the flag is 0 again.
 * Returns 0, or -1 when one of them failed. */
static int set_effective_ids( uid_t uid, gid_t gid )
{
    sigset_t all, old;
    int ret, err;

    sigfillset( &all );
    sigprocmask( SIG_BLOCK, &all, &old );
    ret = uid == (uid_t)-1 ? 0 : seteuid( uid );
    if (!ret) ret = setegid( gid );
    err = errno;
    set_not_dumpable();
    sigprocmask( SIG_SETMASK, &old, NULL );
    errno = err;
    return ret;
}

static int set_egid( gid_t gid )
{
    return set_effective_ids( -1, gid );
}

enum sysrun_conf sysrun_conf_get( const char *key, char *value, size_t size )
{
    struct wex_sysrun_conf conf;

    wex_sysrun_conf_load( SYSRUN_CONF, &conf );
    switch (wex_sysrun_conf_get( &conf, key, value, size ))
    {
    case WEX_SYSRUN_CONF_ABSENT: return SYSRUN_CONF_ABSENT;
    case WEX_SYSRUN_CONF_VALUE: return SYSRUN_CONF_VALUE;
    default: return SYSRUN_CONF_INVALID;
    }
}

/* "group" and "machine_root" of the configuration, each given exactly once, and the number of its "admins_user" */
static int read_config( char *group, size_t group_size, uid_t *admins )
{
    struct wex_sysrun_conf conf;

    machine_root[0] = 0;
    if (!wex_sysrun_conf_load( SYSRUN_CONF, &conf ) ||
        wex_sysrun_conf_get( &conf, "group", group, group_size ) != WEX_SYSRUN_CONF_VALUE ||
        wex_sysrun_conf_get( &conf, "machine_root", machine_root, sizeof(machine_root) ) != WEX_SYSRUN_CONF_VALUE)
    {
        machine_root[0] = 0;
        return 0;
    }
    *admins = wex_sysrun_conf_admins_uid( &conf );
    return machine_root[0] == '/';
}

/* called first thing in main() */
void sysrun_init(void)
{
#ifdef __linux__
    char group[64];
    struct group *gr;
    gid_t rgid, egid, sgid;
    uid_t ruid, euid, suid, admins = -1;

    if (getresgid( &rgid, &egid, &sgid ) || getresuid( &ruid, &euid, &suid ))
        fatal_error( "cannot read the ids: %s\n", strerror( errno ));
    /* the user's own rights first: nothing below, the group's name service included, runs with the account's */
    if (euid != ruid && set_effective_ids( ruid, egid ))
        fatal_error( "cannot drop the effective user: %s\n", strerror( errno ));
    /* only the launcher gives a process an effective and saved group that differs from the real one */
    if (rgid == sgid || egid != sgid || !read_config( group, sizeof(group), &admins ) ||
        !(gr = getgrnam( group )) || gr->gr_gid != sgid)
    {
        /* not a server of the system role: a second user id has no use here and must not stay */
        if (ruid != suid) fatal_error( "started with a second user id (%u, saved %u), but not by wex-sysrun\n",
                                       (unsigned int)ruid, (unsigned int)suid );
        return;
    }
    if (admins == (uid_t)-1)
        fatal_error( "admins_user in %s names no account of /etc/passwd\n", SYSRUN_CONF );
    if (admins == ruid || euid != admins || suid != admins)
        fatal_error( "started with the system group but without the account of admins_user (user ids %u, %u, %u): "
                     "only wex-sysrun may start this server\n", (unsigned int)ruid, (unsigned int)euid, (unsigned int)suid );
    system_gid = sgid;
    user_gid = rgid;
    user_uid = ruid;
    admins_uid = admins;
    if (set_egid( user_gid )) fatal_error( "cannot drop the system group: %s\n", strerror( errno ));
    sysrun_active = 1;
#endif
}

const char *sysrun_machine_root(void)
{
    return sysrun_active ? machine_root : NULL;
}

gid_t sysrun_group(void)
{
    return system_gid;
}

int sysrun_raise(void)
{
    int err = errno;

    if (!sysrun_active || is_raised) return 0;
    if (set_egid( system_gid )) return 0;  /* the operation then fails with the user's rights */
    is_raised = 1;
    errno = err;
    return 1;
}

void sysrun_drop( int raised )
{
    int err = errno;

    if (!raised) return;
    if (set_egid( user_gid )) fatal_error( "cannot drop the system group: %s\n", strerror( errno ));
    is_raised = 0;
    errno = err;
}

/* The server of session 0: systemd starts it with its own ids, not the launcher, so nothing above has made it non-dumpable. The
 * programs of session 0 share its account and could read its memory; and the accounts helper serves only a server that is protected
 * (tools/wex-accountsd, peer_ok), so without this it refuses every request (B404). */
void sysrun_protect_server(void)
{
    set_not_dumpable();
}

int sysrun_process_privileged( const struct process *process )
{
    return sysrun_active && process && process->peer_uid == getuid() && process->peer_gid == system_gid;
}

/* The system role's authority (WineExplorer R2): a process started over the system role connection
 * (sysrun_process_privileged) whose primary token is SYSTEM's and holds SeTcbPrivilege. Wine's administrator token
 * holds SeTcbPrivilege too, so the privilege alone proves nothing; SYSTEM's token alone is not enough either, since
 * the connection is what the launcher vouches for. Session 0 has no system role connection: callers there decide
 * for themselves. */
int sysrun_process_is_tcb_system( struct process *process )
{
    return sysrun_process_privileged( process ) && process->token &&
           token_service_account( process->token ) == SERVICE_ACCOUNT_SYSTEM &&
           token_has_privilege( process->token, SeTcbPrivilege );
}

int sysrun_raise_for_current(void)
{
    return sysrun_active && current && sysrun_process_privileged( current->process ) ? sysrun_raise() : 0;
}

/* ---- the system role (C3) ---------------------------------------------------------------------------------- */

/* The live value. A latch at the end of init_registry (B112 hardening, batch 1137) read the role as off for a server
 * whose prefix gets its elevation helper value after the server started (a new prefix: the suite's, setup's), which
 * then never started winedevice.exe with SYSTEM's token; the flip the latch was for is in docs/KNOWN_BUGS.md (B115).
 *
 * With the role off a launcher-started server keeps the creator's system group for a child that has neither a
 * service token nor an elevated one (sysrun_process_created returns first). That mode is only for test images
 * (WEX_ELEVATION=0): every installed machine has the role on since 2026-11-23 (setup-machine-root.sh). */
static int system_role_enabled(void)
{
    return sysrun_active && elevation_enforced();
}

/* Safe Mode (docs/SAFE_MODE.md): /run/wineexplorer/bootmode, a regular file that root owns and others cannot write,
 * in a root-owned directory that others cannot write, says safe, safenet or safecmd. Read once: the mode does not
 * change during a start. The same source of truth as the launcher's and the broker's; SafeBoot\Option is not used
 * (an elevated program can write it). */
int sysrun_safe_boot(void)
{
    static int safe = -1;
    struct stat st;
    char buf[16];
    ssize_t n;
    int fd;

    if (safe != -1) return safe;
    safe = 0;
    if (lstat( "/run/wineexplorer", &st ) || !S_ISDIR( st.st_mode ) || st.st_uid || (st.st_mode & 022)) return 0;
    if ((fd = open( "/run/wineexplorer/bootmode", O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC )) == -1) return 0;
    if (!fstat( fd, &st ) && S_ISREG( st.st_mode ) && !st.st_uid && !(st.st_mode & 022) &&
        (n = read( fd, buf, sizeof(buf) - 1 )) > 0)
    {
        buf[n] = 0;
        buf[strcspn( buf, "\r\n" )] = 0;
        safe = !strcmp( buf, "safe" ) || !strcmp( buf, "safenet" ) || !strcmp( buf, "safecmd" );
    }
    close( fd );
    return safe;
}

static const struct sid authenticated_users_sid = { SID_REVISION, 1, SECURITY_NT_AUTHORITY, { SECURITY_AUTHENTICATED_USER_RID } };
static const struct sid local_service_account_sid = { SID_REVISION, 1, SECURITY_NT_AUTHORITY, { SECURITY_LOCAL_SERVICE_RID } };
static const struct sid network_service_account_sid = { SID_REVISION, 1, SECURITY_NT_AUTHORITY, { SECURITY_NETWORK_SERVICE_RID } };

/* sysrun_account of an elevated process (the broker's); the service accounts are SERVICE_ACCOUNT_* */
#define SYSRUN_ACCOUNT_ELEVATED 3

/* Give a process or thread of the system role the descriptor of a Windows service process: SYSTEM (and the service
 * account) full control; Administrators query and read the descriptor, so full access needs SeDebugPrivilege;
 * Users and Authenticated Users only the limited query and SYNCHRONIZE, so that task managers can list it.
 * The owner and group come from the token. */
static int protect_object( struct object *obj, struct token *token, int account, int is_thread )
{
    /* an elevated process (B8): the full token's Administrators have full control of it, as they have of any
     * elevated process, but the user's limited token (Administrators is deny-only in it) has the limited query only. The
     * owner is the token's owner, Administrators, never the user: an owner always gets WRITE_DAC. */
    const unsigned int admin_mask = account == SYSRUN_ACCOUNT_ELEVATED ? GENERIC_ALL :
                                    is_thread ? THREAD_QUERY_INFORMATION | THREAD_QUERY_LIMITED_INFORMATION | SYNCHRONIZE | READ_CONTROL
                                              : PROCESS_QUERY_INFORMATION | PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE | READ_CONTROL;
    const unsigned int user_mask = (is_thread ? THREAD_QUERY_LIMITED_INFORMATION : PROCESS_QUERY_LIMITED_INFORMATION) | SYNCHRONIZE;
    const struct sid *acct = account == SERVICE_ACCOUNT_LOCAL_SERVICE ? &local_service_account_sid :
                             account == SERVICE_ACCOUNT_NETWORK_SERVICE ? &network_service_account_sid : NULL;
    size_t acl_size = sizeof(struct acl) + 4 * sizeof(struct ace) + sid_len( &local_system_sid ) + sid_len( &builtin_admins_sid ) +
                      sid_len( &builtin_users_sid ) + sid_len( &authenticated_users_sid ) + (acct ? sid_len( acct ) + sizeof(struct ace) : 0);
    size_t owner_len = account == SYSRUN_ACCOUNT_ELEVATED ? sid_len( &builtin_admins_sid ) : 0;
    size_t size = sizeof(struct security_descriptor) + owner_len + acl_size;
    struct security_descriptor *sd;
    struct acl *acl;
    struct ace *ace;
    int ret;

    if (!(sd = mem_alloc( size ))) return 0;
    memset( sd, 0, size );
    sd->control = SE_DACL_PRESENT;
    sd->dacl_len = acl_size;
    if (owner_len)  /* the token's owner would be the user */
    {
        sd->owner_len = owner_len;
        memcpy( sd + 1, &builtin_admins_sid, owner_len );
    }
    acl = (struct acl *)((char *)(sd + 1) + owner_len);
    acl->revision = ACL_REVISION;
    acl->size = acl_size;
    acl->count = acct ? 5 : 4;
    ace = set_ace( ace_first( acl ), &local_system_sid, ACCESS_ALLOWED_ACE_TYPE, 0, GENERIC_ALL );
    if (acct) ace = set_ace( ace_next( ace ), acct, ACCESS_ALLOWED_ACE_TYPE, 0, GENERIC_ALL );
    ace = set_ace( ace_next( ace ), &builtin_admins_sid, ACCESS_ALLOWED_ACE_TYPE, 0, admin_mask );
    ace = set_ace( ace_next( ace ), &builtin_users_sid, ACCESS_ALLOWED_ACE_TYPE, 0, user_mask );
    set_ace( ace_next( ace ), &authenticated_users_sid, ACCESS_ALLOWED_ACE_TYPE, 0, user_mask );
    ret = set_sd_defaults_from_token( obj, sd, OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                                      token );
    free( sd );
    return ret;
}

int sysrun_process_created( struct process *process, int is_root )
{
    struct token *token;
    int account, ret = 1;

    if (!system_role_enabled())
    {
        /* Without enforced elevation the role's protections are off, but a new process's raised file access still
         * follows the system group its Unix process keeps (new_process gives ntdll the same answer): a sandbox
         * loses both */
        if (sysrun_active && !is_root && !token_keeps_system_group( process->token )) process->peer_gid = -1;
        return 1;
    }
    if (is_root)
    {
        /* the connection has the system group: the launcher started it. It gets the SYSTEM token only when its main
         * image is a system program of the machine root, but its descriptor protects it from the start */
        if (!sysrun_process_privileged( process )) return 1;
        if (!(token = token_create_service( SERVICE_ACCOUNT_SYSTEM, token_get_session_id( process->token ) ))) return 0;
        ret = protect_object( &process->obj, token, SERVICE_ACCOUNT_SYSTEM, 0 );
        process->sysrun_account = SERVICE_ACCOUNT_SYSTEM;
        process->sysrun_pending = 1;
        process->sysrun_protected = 1;
        release_object( token );
        return ret;
    }
    if ((account = token_service_account( process->token )) < 0)
    {
        /* The standing is that of the process that made this one (create_process), so a process that was
         * started by one with the system group looks as if it had it too. Only an elevated process (its Unix process
         * keeps the group: new_process tells ntdll) keeps the raised file access; any other loses it, a sandbox an
         * elevated process derives from its own token too (token_is_elevated) */
        if (!token_is_elevated( process->token ))
        {
            process->peer_gid = -1;
            return 1;
        }
        process->sysrun_protected = 1;
        process->sysrun_account = SYSRUN_ACCOUNT_ELEVATED;
        return token_protect_elevated( process->token ) &&
               protect_object( &process->obj, process->token, SYSRUN_ACCOUNT_ELEVATED, 0 );
    }
    process->sysrun_protected = 1;
    process->sysrun_account = account;
    /* The standing of a new process is that of the process that made it (create_process), so
     * a service started by services.exe would look like it has the system group. Its Unix process drops the group
     * (new_process tells ntdll) and so does the server's view of it; a restricted SYSTEM token too */
    if (!token_keeps_system_group( process->token )) process->peer_gid = -1;
    return protect_object( &process->obj, process->token, account, 0 );
}

int sysrun_thread_created( struct thread *thread )
{
    struct process *process = thread->process;

    if (!process->sysrun_protected || thread->obj.sd) return 1;
    return protect_object( &thread->obj, process->token, process->sysrun_account, 1 );
}

/* The machine root's images that the server trusts, and for what. Each is recognised by the device and inode of
 * the mapped file (machine_image_roles), never by a path string. */
#define IMAGE_SYSTEM      0x1  /* may be the main image of a system group root process (it gets SYSTEM's token) */
#define IMAGE_BROKER      0x2  /* the installed elevation broker (production names only) */
#define IMAGE_DIALOG      0x4  /* E1-S18e R8 step 3c: the credentials dialog */
#define IMAGE_SAFE_SHELL  0x8  /* an administrator's elevated desktop in Safe Mode */

static const struct
{
    const char  *path;   /* below the machine root */
    unsigned int roles;
} machine_images[] =
{
    { "/drive_c/windows/system32/services.exe",   IMAGE_SYSTEM },
    { "/drive_c/windows/system32/wexelevate.exe", IMAGE_SYSTEM | IMAGE_BROKER },
    { "/drive_c/windows/system32/wineboot.exe",   IMAGE_SYSTEM },
    { "/drive_c/windows/system32/winedevice.exe", IMAGE_SYSTEM },
    { "/drive_c/windows/syswow64/wineboot.exe",   IMAGE_SYSTEM },
    { "/drive_c/windows/syswow64/winedevice.exe", IMAGE_SYSTEM },
    { "/drive_c/windows/syswow64/wexelevate.exe", IMAGE_BROKER },
    { "/drive_c/windows/system32/consent.exe",    IMAGE_DIALOG },
    { "/drive_c/windows/syswow64/consent.exe",    IMAGE_DIALOG },
    { "/drive_c/windows/explorer.exe",            IMAGE_SAFE_SHELL },
};

static void kill_unverified( void *private )
{
    struct process *process = private;

    kill_process( process, 1 );
    release_object( process );
}

/* the roles, out of those asked, of the machine-root image that st is (device and inode); 0 when none */
static unsigned int machine_image_roles( const struct stat *st, unsigned int asked )
{
    char path[PATH_MAX];
    struct stat ref;
    unsigned int i, roles = 0;

    for (i = 0; i < ARRAY_SIZE(machine_images); i++)
    {
        if (!(machine_images[i].roles & asked)) continue;
        if ((unsigned int)snprintf( path, sizeof(path), "%s%s", machine_root, machine_images[i].path ) >= sizeof(path))
            continue;
        if (!stat( path, &ref ) && ref.st_dev == st->st_dev && ref.st_ino == st->st_ino)
            roles |= machine_images[i].roles & asked;
    }
    return roles;
}

/* the broker identity holds only with the primary token it had when its image was recognised */
static void pin_broker( struct process *process )
{
    struct luid modified;

    token_get_ids( process->token, &process->wex_broker_token_id, &modified );
    process->wex_broker_image = 1;
}

void sysrun_main_image( struct process *process, struct fd *fd )
{
    struct stat st;
    struct token *token;
    int unix_fd, broker = 0;

    /* The elevation broker is recognised by the actual mapped file (device and inode of the
     * machine-root wexelevate.exe), whether services.exe started it or not; never by an image
     * string, the SYSTEM SID alone or a parent claim. Decided once, on the first executable
     * image: a process that maps the broker later, as a second executable, never becomes it. */
    if (!process->wex_image_seen)
    {
        process->wex_image_seen = 1;
        if (system_role_enabled() && fd && (unix_fd = get_unix_fd( fd )) != -1 &&
            !fstat( unix_fd, &st ) && S_ISREG( st.st_mode ))
        {
            unsigned int roles = machine_image_roles( &st, IMAGE_BROKER | (process->wex_creator ? IMAGE_DIALOG : 0) );

            broker = !!(roles & IMAGE_BROKER);
            /* R8 3c: a protected dialog whose first executable image is the machine-root consent.exe;
             * mapping it later, as a second executable, never counts */
            process->wex_dialog_image = !!(roles & IMAGE_DIALOG);
#ifdef WEX_R8_SERVER_TEST
            if (process->wex_creator)
                fprintf( stderr, "wex-r8: dialog %04x image consent=%d\n", process->id, process->wex_dialog_image );
#endif
        }
    }

#ifdef WEX_E1S6_TRANSPORT_TEST
    e1lab_sysrun_main_image( process, fd, system_role_enabled() );  /* R5: wex_e1lab_sysrun.c */
#endif
    /* only sysrun_process_created sets sysrun_pending, and only with the system role; checking the role here too
     * keeps a stale bit (B112) from ever giving a process SYSTEM's token */
    if (!process->sysrun_pending || !system_role_enabled())
    {
        process->sysrun_pending = 0;
        if (broker) pin_broker( process );
        return;
    }
    process->sysrun_pending = 0;
    /* device and inode of the mapped file, never the NT path: that goes through the user's prefix links */
    if (fd && (unix_fd = get_unix_fd( fd )) != -1 && !fstat( unix_fd, &st ) && S_ISREG( st.st_mode ))
    {
        /* An administrator's elevated desktop in Safe Mode (the launcher's safe-shell): the machine root's
         * explorer.exe, with the full token this server gives an administrator's programs only in Safe Mode. It keeps
         * that token (not SYSTEM's) and is protected as an elevated process, as one the broker starts
         * (docs/SAFE_MODE_ELEVATED_DESKTOP.md). Without both, it is ended below as any other image. */
        if (sysrun_safe_boot() && token_is_elevated( process->token ) &&
            machine_image_roles( &st, IMAGE_SAFE_SHELL ))
        {
            struct thread *thread;
            int ok;

            process->sysrun_account = SYSRUN_ACCOUNT_ELEVATED;
            ok = token_protect_elevated( process->token ) &&
                 protect_object( &process->obj, process->token, SYSRUN_ACCOUNT_ELEVATED, 0 );
            /* the threads it has were protected as SYSTEM's when it was created: they get the elevated descriptor */
            LIST_FOR_EACH_ENTRY( thread, &process->thread_list, struct thread, proc_entry )
                if (ok) ok = protect_object( &thread->obj, process->token, SYSRUN_ACCOUNT_ELEVATED, 1 );
            if (ok) return;
        }
        if (machine_image_roles( &st, IMAGE_SYSTEM ) &&
            (token = token_create_service( SERVICE_ACCOUNT_SYSTEM, process->session_id )))
        {
            /* R7: the descriptor of a system process that is not a service (its services get theirs from
             * create_service_token); without it the process is ended below */
            if (token_protect_system( token, 0 ))
            {
                release_object( process->token );
                process->token = token;
                if (broker) pin_broker( process );
                return;
            }
            release_object( token );
        }
    }
    fprintf( stderr, "wineserver: process %04x has the system group but its image is not a system program of the machine root\n",
             process->id );
    process->peer_gid = -1;  /* no more raised file access from now on */
    /* killed from the main loop: this runs in a request of the process itself */
    grab_object( process );
    add_timeout_user( -TICKS_PER_SEC / 100, kill_unverified, process );
}

int sysrun_process_is_broker( struct process *process )
{
    struct luid id, modified;

#if defined(WEX_E1S6_TRANSPORT_TEST) && defined(WEX_E1_TEST_HOOKS)
    /* lab only: the test broker image; it has no pinned primary */
    if (process->e1s6_broker_image && sysrun_process_is_system( process ) &&
        token_service_account( process->token ) == SERVICE_ACCOUNT_SYSTEM) return 1;
#endif
    if (!process->wex_broker_image || !sysrun_process_is_system( process ) ||
        token_service_account( process->token ) != SERVICE_ACCOUNT_SYSTEM) return 0;
    token_get_ids( process->token, &id, &modified );
    return !memcmp( &id, &process->wex_broker_token_id, sizeof(id) );
}

int sysrun_desktops_enforced(void)
{
    return system_role_enabled();
}

int sysrun_process_is_system( struct process *process )
{
    return system_role_enabled() && process->sysrun_protected && !process->sysrun_pending &&
           process->sysrun_account == SERVICE_ACCOUNT_SYSTEM;
}

/* The S6 lab endorsement (wex_e1lab_sysrun.c); refused without the lab switches. */
int sysrun_e1s6_endorse( const void *data, unsigned int size )
{
#if defined(WEX_E1S6_TRANSPORT_TEST) && defined(__linux__)
    if (e1lab_sysrun_e1s6_endorse( data, size )) return 1;
#endif
    set_error( STATUS_ACCESS_DENIED );
    return 0;
}

int sysrun_check_process_access( struct process *target, unsigned int access )
{
    if (!target->sysrun_protected || target == current->process) return 1;
    return check_object_access( NULL, &target->obj, &access );
}

/* ---- files that elevated programs make in the machine root (BXSRV-25, docs/ELEVATED_FILE_OWNERSHIP.md) ----------
 *
 * An elevated program runs with the user's uid, so a file it makes would be the user's, and any program of that user
 * could change it afterwards. The server makes it instead with the file system uid of admins_user, which it has as
 * its saved uid: the file is never the user's, not for a moment. The switch is around one system call, and only
 *  - for a client of the system role (sysrun_process_privileged), and
 *  - in a folder of the machine root: its group is the system group, its owner root, admins_user or session 0's
 *    account. The folder is opened first and the call made relative to it, so it is the one that was checked.
 * The effective uid stays the user's. */

uid_t sysrun_admins_uid(void)
{
    static int read_once;
    struct wex_sysrun_conf conf;

    /* session 0's server is not started by the launcher: it needs the uid to name the owner of such files, and the machine root's
     * name to find a place in it quickly */
    if (admins_uid == (uid_t)-1 && session0_server && !read_once)
    {
        read_once = 1;
        wex_sysrun_conf_load( SYSRUN_CONF, &conf );
        admins_uid = wex_sysrun_conf_admins_uid( &conf );
        if (wex_sysrun_conf_get( &conf, "machine_root", machine_root, sizeof(machine_root) ) != WEX_SYSRUN_CONF_VALUE) machine_root[0] = 0;
    }
    return admins_uid;
}

/* the file system uid, asked back: setfsuid reports no failure. The process stays not dumpable (as set_effective_ids) */
static int set_file_uid( uid_t uid )
{
#ifdef __linux__
    sigset_t all, old;
    int ret, err = errno;

    sigfillset( &all );
    sigprocmask( SIG_BLOCK, &all, &old );
    setfsuid( uid );
    ret = (uid_t)setfsuid( -1 ) == uid;
    set_not_dumpable();
    sigprocmask( SIG_SETMASK, &old, NULL );
    errno = ret ? err : EPERM;
    return ret;
#else
    errno = EPERM;
    return 0;
#endif
}

static void restore_file_uid(void)
{
    if (!set_file_uid( user_uid )) fatal_error( "cannot return to the user's file system uid\n" );
}

int sysrun_owns_for_current( const struct stat *st )
{
    return sysrun_active && current && sysrun_process_privileged( current->process ) &&
           st->st_uid == admins_uid && st->st_gid == system_gid;
}

int sysrun_owner_raise( int fd, const struct stat *st )
{
    return sysrun_fd_in_place( fd ) && sysrun_owns_for_current( st ) && set_file_uid( admins_uid );
}

void sysrun_owner_drop( int raised )
{
    if (raised) restore_file_uid();
}

int sysrun_is_machine_folder( const struct stat *st )
{
    return sysrun_active && S_ISDIR( st->st_mode ) && st->st_gid == system_gid &&
           (!st->st_uid || st->st_uid == sysrun_admins_uid() || st->st_uid == session0_hive_owner());
}

/* is it the root of the machine's drive C? */
int sysrun_is_drive_c( const struct stat *st )
{
    char path[PATH_MAX];
    struct stat st_root;

    return sysrun_is_machine_folder( st ) && (unsigned int)snprintf( path, sizeof(path), "%s/drive_c", machine_root ) < sizeof(path) &&
           !lstat( path, &st_root ) && st->st_dev == st_root.st_dev && st->st_ino == st_root.st_ino;
}

/* ---- where the system group may be used (BXSRV-37) ----------------------------------------------------------------
 *
 * An elevated program has the user's uid, and the group is all it has more. On a path that the user can bend, any program
 * of the user could lead it into the machine root and have the group's rights used there. So the group is for one case
 * only: the folder of the entry lies in the machine root, and every link on the way belongs to root, admins_user or session
 * 0's account and is in a folder of one of them. The folder is held open (O_PATH) and the call made relative to it, with
 * the entry's own name and without following it: what was looked at is what is used. Everything else is done with the
 * user's own rights, as for a program that is not elevated.
 *
 * One more use of the group gives nobody anything: on a file or folder that the user owns, because the user could open it up at
 * any time. An elevated program needs it for what it has locked in the user's own folders (a descriptor for Administrators
 * only), which has the system group and no rights for the user (find_users_place). */

struct place
{
    int  dir;                 /* the entry's folder (O_PATH) */
    int  slash;               /* the path ended in a slash: only a folder is meant */
    char leaf[NAME_MAX + 1];  /* "." for the folder itself */
};

#define PLACE_DIR (O_PATH | O_DIRECTORY | O_CLOEXEC)

int sysrun_is_trusted_owner( uid_t uid )
{
    return uid != (uid_t)-1 && (!uid || uid == sysrun_admins_uid() || uid == session0_hive_owner() || (session0_server && uid == getuid()));
}

/* An owner says something only where this system wrote it down. On a volume that a user brings along (a disk, an image) the ids are whatever
 * its maker wrote. For the system group only two file systems count: the machine root's and that of "/". Without the group an elevated
 * program still has the user's rights. A program of session 0 has nothing else, and would lose a separate /usr: for it also those count
 * that are mounted with set-user-id programs, since there the kernel itself goes by root's name on a file (a user's volume is mounted
 * without). In memory (tmpfs, /dev) and in /sys nobody brings anything along. In /proc only the links at the top are the kernel's ("self",
 * "mounts"): a process's "cwd", "root" and open files lead where that process likes. fd: the link, dir: its folder */
static int is_owner_known( int fd, int dir )
{
    struct stat st, st_link;
#ifdef __linux__
    struct statfs fs;
#endif

    if (fstat( fd, &st_link )) return 0;
    if ((!stat( machine_root, &st ) && st.st_dev == st_link.st_dev) || (!stat( "/", &st ) && st.st_dev == st_link.st_dev)) return 1;
#ifdef __linux__
    if (!session0_server || fstatfs( fd, &fs )) return 0;
    switch ((unsigned int)fs.f_type)
    {
    case 0x62656572: /* SYSFS_MAGIC */
    case 0x01021994: /* TMPFS_MAGIC */
        return 1;
    case 0x9fa0: /* PROC_SUPER_MAGIC */
        return !fstat( dir, &st ) && st.st_ino == 1; /* PROC_ROOT_INO */
    }
    return (fs.f_flags & 0x20 /* ST_VALID */) && !(fs.f_flags & 0x02 /* ST_NOSUID */);
#else
    return 0;
#endif
}

/* step 3 of stored descriptors (docs/STORED_FILE_DESCRIPTORS.md): does the owner of the open file fd say that the system
 * wrote it? Root, admins_user or session 0's account, on a volume of this system (is_owner_known): the same rule as for
 * the system group's paths, for a user's server that believes a machine file's descriptor without the key */
int sysrun_owner_says_system( int fd, const struct stat *st )
{
    return sysrun_is_trusted_owner( st->st_uid ) && is_owner_known( fd, fd );
}

/* does the folder lie in the machine root, or is it that? Asked upwards, so no name counts */
static int is_in_machine_root( int dir )
{
    struct stat root, st, prev = { 0 };
    int cur, next, depth, ret = 0;

    if (stat( machine_root, &root ) || (cur = openat( dir, ".", PLACE_DIR )) == -1) return 0;
    for (depth = 0; depth < PATH_MAX / 2; depth++)
    {
        if (fstat( cur, &st )) break;
        if ((ret = st.st_dev == root.st_dev && st.st_ino == root.st_ino)) break;
        if (depth && st.st_dev == prev.st_dev && st.st_ino == prev.st_ino) break;  /* the top */
        prev = st;
        next = openat( cur, "..", PLACE_DIR );
        close( cur );
        if ((cur = next) == -1) return 0;
    }
    close( cur );
    return ret;
}

/* the usual case in one call: a name below the machine root's drive C: without a link on the way. -1 when it is another */
static int find_place_on_drive_c( const char *path, int follow, struct place *place )
{
#ifdef SYS_openat2
    static const char drive[] = "/dosdevices/c:/";
    struct { unsigned long long flags, mode, resolve; } how = { PLACE_DIR, 0, 0x08 /* RESOLVE_BENEATH */ | 0x04 /* RESOLVE_NO_SYMLINKS */ };
    size_t root_len = strlen( machine_root ), len, start;
    char dir[PATH_MAX];
    struct stat st;
    int base, fd;

    if (strncmp( path, machine_root, root_len ) || strncmp( path + root_len, drive, sizeof(drive) - 1 )) return -1;
    if ((len = strlen( path )) >= sizeof(dir) || path[len - 1] == '/') return -1;
    for (start = len; path[start - 1] != '/'; start--) ;
    if (len - start > NAME_MAX || !strcmp( path + start, "." ) || !strcmp( path + start, ".." )) return -1;
    root_len += sizeof(drive) - 1;
    memcpy( dir, path, root_len );
    dir[root_len] = 0;
    if ((base = open( dir, PLACE_DIR )) == -1) return -1;
    if (!is_in_machine_root( base )) { close( base ); return -1; }
    while (root_len < start && path[root_len] == '/') root_len++;
    memcpy( dir, path + root_len, start - root_len );
    strcpy( dir + start - root_len, start == root_len ? "." : "" );
    fd = syscall( SYS_openat2, base, dir, &how, sizeof(how) );
    close( base );
    if (fd == -1) return -1;
    if (follow && !fstatat( fd, path + start, &st, AT_SYMLINK_NOFOLLOW ) && S_ISLNK( st.st_mode )) { close( fd ); return -1; }
    place->dir = fd;
    place->slash = 0;
    strcpy( place->leaf, path + start );
    return 0;
#else
    return -1;
#endif
}

/* A client with the group can have the user's own prefix instead of the machine root as its prefix: an administrator's desktop in
 * Safe Mode, or services.exe of the user's session. The links of that prefix are the user's: its drives, and the machine's folders on
 * drive C:. A name that is spelled as one on a drive of exactly this prefix (config_dir_fd, the one that this server serves) is
 * taken for what it stands for, but only while the link says just that: Z: is "/", and C:\windows and the others are the folders of the
 * same name in the machine root. With any other target the user's link counts as one. An elevated program's own prefix is the
 * machine root, whose links are root's; for it a name below the user's prefix is a path like any other.
 * Returns the name without these links, or path. */
static const char *own_prefix_path( const char *path, int follow, char buffer[PATH_MAX] )
{
    static const char drives[] = "/dosdevices/", public[] = "users/Public";
    const char *rest = strstr( path, drives );
    char name[PATH_MAX], target[PATH_MAX], want[PATH_MAX];
    struct stat st, st_config;
    size_t len;
    ssize_t size;

    if (!rest || rest == path || config_dir_fd == -1) return path;
    len = rest - path;
    rest += sizeof(drives) - 1;
    if ((strncmp( rest, "c:", 2 ) && strncmp( rest, "z:", 2 )) || rest[2] != '/') return path;
    memcpy( name, path, len );
    name[len] = 0;
    if (stat( name, &st ) || fstat( config_dir_fd, &st_config ) || st.st_dev != st_config.st_dev || st.st_ino != st_config.st_ino) return path;

    if (*rest == 'z')
    {
        rest += 2;
        memcpy( name, path, rest - path );
        name[rest - path] = 0;
        if (readlink( name, target, sizeof(target) ) != 1 || target[0] != '/') return path;
        return rest;  /* starts with a slash */
    }
    rest += 3;
    rest += strspn( rest, "/" );
    len = strcspn( rest, "/" );
    if (!strncmp( rest, public, sizeof(public) - 1 ) && (!rest[sizeof(public) - 1] || rest[sizeof(public) - 1] == '/')) len = sizeof(public) - 1;
    if (!len || (!rest[len] && !follow)) return path;  /* (the link itself is the user's) */
    if (snprintf( name, sizeof(name), "%.*s%.*s", (int)(rest - path), path, (int)len, rest ) >= sizeof(name) ||
        snprintf( want, sizeof(want), "%s/drive_c/%.*s", machine_root, (int)len, rest ) >= sizeof(want) ||
        snprintf( buffer, PATH_MAX, "%s/dosdevices/c:/%s", machine_root, rest ) >= PATH_MAX) return path;
    if ((size = readlink( name, target, sizeof(target) - 1 )) <= 0) return path;
    target[size] = 0;
    return strcmp( target, want ) ? path : buffer;
}

/* What a walk along a path finds */
enum walk_result
{
    WALK_FAILED,     /* something on the way is missing or cannot be looked at */
    WALK_USERS_LINK, /* a link that is not ours: place->leaf is its name, *uid its owner */
    WALK_DONE        /* place is the entry's */
};

/* Walks along a path, step by step with open descriptors. follow: a link that the path itself names counts for what it leads to. A link
 * is followed only if it is root's, admins_user's or session 0's, in a folder of one of them (is_owner_known) where users cannot put
 * it: in one that they may write and that is not sticky they can move it there from elsewhere. errno says why a walk failed. */
static enum walk_result walk_path( const char *path, int follow, struct place *place, uid_t *uid )
{
    char rest[PATH_MAX], target[PATH_MAX];
    int cur, next, fd, links = 0, err;
    enum walk_result ret = WALK_FAILED;
    struct stat st, st_dir;

    if (!*path || strlen( path ) >= sizeof(rest))
    {
        errno = *path ? ENAMETOOLONG : ENOENT;
        return WALK_FAILED;
    }
    if ((cur = open( *path == '/' ? "/" : ".", PLACE_DIR )) == -1) goto done;
    strcpy( rest, path );
    for (;;)
    {
        char *name = rest + strspn( rest, "/" ), *end = name + strcspn( name, "/" ), *tail = end + strspn( end, "/" );
        size_t len = end - name;
        int last = !*tail;

        place->slash = last && *end;
        if (len > NAME_MAX)
        {
            errno = ENAMETOOLONG;
            goto done;
        }
        memcpy( place->leaf, name, len );
        place->leaf[len] = 0;
        if (!len) strcpy( place->leaf, "." );
        if (!len || (last && !strcmp( place->leaf, "." ))) break;
        if (!strcmp( place->leaf, "." )) next = openat( cur, ".", PLACE_DIR );
        else if (!strcmp( place->leaf, ".." )) next = openat( cur, "..", PLACE_DIR );
        else
        {
            if (fstatat( cur, place->leaf, &st, AT_SYMLINK_NOFOLLOW ))
            {
                if (last && errno == ENOENT) break;  /* to be made */
                goto done;
            }
            if (last && (!S_ISLNK( st.st_mode ) || (!follow && !place->slash))) break;
            if (S_ISLNK( st.st_mode ))
            {
                ssize_t size;

                if (++links > 40)
                {
                    errno = ELOOP;
                    goto done;
                }
                if ((fd = openat( cur, place->leaf, O_PATH | O_NOFOLLOW | O_CLOEXEC )) == -1) goto done;
                if (fstat( fd, &st ) || fstat( cur, &st_dir ) || !S_ISLNK( st.st_mode )) size = -1;
                else if (!sysrun_is_trusted_owner( st.st_uid ) || !sysrun_is_trusted_owner( st_dir.st_uid ) || !is_owner_known( fd, cur ) ||
                         (st_dir.st_mode & (S_IWOTH | S_ISVTX)) == S_IWOTH)
                {
                    *uid = sysrun_is_trusted_owner( st.st_uid ) ? st_dir.st_uid : st.st_uid;
                    ret = WALK_USERS_LINK;
                    size = -1;
                }
                else size = readlinkat( fd, "", target, sizeof(target) );
                close( fd );
                if (size <= 0 || size + strlen( end ) >= sizeof(target))
                {
                    errno = size <= 0 ? ENOENT : ENAMETOOLONG;
                    goto done;
                }
                strcpy( target + size, end );
                strcpy( rest, target );
                next = rest[0] == '/' ? open( "/", PLACE_DIR ) : openat( cur, ".", PLACE_DIR );
                close( cur );
                if ((cur = next) == -1) goto done;
                continue;
            }
            next = openat( cur, place->leaf, PLACE_DIR | O_NOFOLLOW );
        }
        close( cur );
        if ((cur = next) == -1) goto done;
        memmove( rest, tail, strlen( tail ) + 1 );
    }
    place->dir = cur;
    cur = -1;
    ret = WALK_DONE;
done:
    err = errno;
    if (cur != -1) close( cur );
    errno = err;
    return ret;
}

/* The place of a path's entry, 0 when the group may be used there. Without it (-1) nothing was changed. The caller has the group
 * raised; errno is kept. */
static int find_place( const char *path, int follow, struct place *place )
{
    char own[PATH_MAX];
    int err = errno;
    uid_t uid;

    if (!*path || strlen( path ) >= PATH_MAX) return -1;
    path = own_prefix_path( path, follow, own );
    if (find_place_on_drive_c( path, follow, place ))
    {
        errno = err;
        if (walk_path( path, follow, place, &uid ) != WALK_DONE)
        {
            errno = err;
            return -1;
        }
        /* whoever owns the links on the way: the group is for the machine root only */
        if (!is_in_machine_root( place->dir ))
        {
            close( place->dir );
            errno = err;
            return -1;
        }
    }
    errno = err;
    return 0;
}

/* ---- links in session 0 (BXSRV-38) -----------------------------------------------------------------------------------
 *
 * Session 0's programs have full rights on the machine root and no user's rights to fall back to. A user may make folders in some places
 * that services use (C:\ProgramData, Temp), and a link in one could lead a service anywhere. So a service gets no file over a link that is
 * not ours: access denied, whatever it leads to. The folder that the walk ended in is held open and used, so a link that is put on the way
 * later changes nothing. A link that is named itself is not followed and does not count: a service can remove a user's link
 * (sysrun_open_link), or no user's folder could be cleaned up. */

static void log_users_link( const char *path, const char *link, uid_t uid )
{
    static unsigned int lines, seen[256];
    unsigned int hash = 2166136261u;
    char text[512], name[128];
    size_t i;

    if (lines >= 500) return;
    /* each one once: a service that asks again and again must not use up the lines */
    for (i = 0; path[i]; i++) hash = (hash ^ (unsigned char)path[i]) * 16777619u;
    if (seen[hash % ARRAY_SIZE(seen)] == hash) return;
    seen[hash % ARRAY_SIZE(seen)] = hash;
    lines++;
    for (i = 0; path[i] && i < sizeof(text) - 1; i++) text[i] = (unsigned char)path[i] < 32 || path[i] == 127 ? '?' : path[i];
    text[i] = 0;
    for (i = 0; link[i] && i < sizeof(name) - 1; i++) name[i] = (unsigned char)link[i] < 32 || link[i] == 127 ? '?' : link[i];
    name[i] = 0;
    fprintf( stderr, "wineserver: a program of session 0 (pid %d) is not led over the link \"%s\" of uid %u: %s\n",
             current ? (int)current->process->unix_pid : -1, name, (unsigned int)uid, text );
}

/* The place of an entry for a program of session 0: 0, or -1 with errno. The caller closes it with close_place */
static int find_session0_place( const char *path, int follow, struct place *place )
{
    uid_t uid;

    sysrun_admins_uid();  /* reads the configuration once */
    if (*path && strlen( path ) < PATH_MAX && !find_place_on_drive_c( path, follow, place )) return 0;
    switch (walk_path( path, follow, place, &uid ))
    {
    case WALK_DONE:
        return 0;
    case WALK_USERS_LINK:
        log_users_link( path, place->leaf, uid );
        errno = EACCES;
        break;
    case WALK_FAILED:
        break;
    }
    return -1;
}

static void close_place( struct place *place )
{
    int err = errno;

    close( place->dir );
    errno = err;
}

static int open_in_session0( const char *path, int flags, mode_t mode )
{
    const int no_link = (flags & O_PATH) && !(flags & O_NOFOLLOW);
    struct place place;
    struct stat st;
    int ret = -1;

    if (find_session0_place( path, !(flags & O_NOFOLLOW), &place )) return -1;
    if (place.slash && (flags & O_CREAT)) errno = EISDIR;  /* as open() */
    else ret = openat( place.dir, place.leaf, flags | O_NOFOLLOW | (place.slash ? O_DIRECTORY : 0), mode );
    if (ret != -1 && no_link && !fstat( ret, &st ) && S_ISLNK( st.st_mode ))
    {
        close( ret );
        ret = -1;
        errno = ELOOP;
    }
    close_place( &place );
    return ret;
}

/* For a program of session 0 that only wants to remove an entry: when that is a link, the link itself (O_PATH), whoever's it is and
 * wherever it leads. The way there must be free of users' links as always. Else -1 with EACCES, as the open before */
int sysrun_open_link( const char *path )
{
    int fd = -1;
#ifdef O_PATH
    struct place place;
    struct stat st;

    if (session0_server && !find_session0_place( path, 0, &place ))
    {
        if (!place.slash && (fd = openat( place.dir, place.leaf, O_PATH | O_NOFOLLOW | O_CLOEXEC )) != -1 &&
            (fstat( fd, &st ) || !S_ISLNK( st.st_mode )))
        {
            close( fd );
            fd = -1;
        }
        close( place.dir );
    }
#endif
    if (fd == -1) errno = EACCES;
    return fd;
}

static int remove_in_session0( const char *path, int is_dir )
{
    struct place place;
    int ret = -1;

    if (find_session0_place( path, 0, &place )) return -1;
    if (place.slash && !is_dir) errno = ENOTDIR;
    else ret = unlinkat( place.dir, place.leaf, is_dir ? AT_REMOVEDIR : 0 );
    close_place( &place );
    return ret;
}

static int rename_or_link_in_session0( const char *old, const char *new, int is_link )
{
    struct place from, to;
    int ret;

    if (find_session0_place( old, 0, &from )) return -1;
    if (find_session0_place( new, 0, &to ))
    {
        close_place( &from );
        return -1;
    }
    ret = is_link ? linkat( from.dir, from.leaf, to.dir, to.leaf, 0 ) : renameat( from.dir, from.leaf, to.dir, to.leaf );
    close_place( &from );
    close_place( &to );
    return ret;
}

static int base_ok;  /* was the folder that relative names start from opened with the group? */

void sysrun_set_base( int ok )
{
    base_ok = ok;
}

/* for an elevated client: the group is raised and the place found (1), or neither (0) */
static int raise_for_place( const char *path, int follow, struct place *place )
{
    int raised;

    if ((*path != '/' && !base_ok) || !(raised = sysrun_raise_for_current())) return 0;
    if (!find_place( path, follow, place )) return 1;
    sysrun_drop( raised );
    return 0;
}

static void drop_place( struct place *place )
{
    int err = errno;

    close( place->dir );
    errno = err;
    sysrun_drop( 1 );
}

static int is_elevated_client(void)
{
    return sysrun_active && current && sysrun_process_privileged( current->process );
}

/* may the user add and remove entries of this folder, or give themselves that right? The group is not raised */
static int user_can_change_folder( int dir )
{
    struct stat st;

    return !faccessat( dir, ".", W_OK | X_OK, AT_EACCESS ) || (!fstat( dir, &st ) && st.st_uid == user_uid);
}

/* openat of a folder's entry with the user's rights, and with the group when the folder is the user's own */
static int open_entry( int dir, const char *name, int flags )
{
    int fd = openat( dir, name, flags ), raised;
    struct stat st;

    if (fd == -1 && errno == EACCES && !fstat( dir, &st ) && st.st_uid == user_uid)
    {
        raised = sysrun_raise();
        fd = openat( dir, name, flags );
        sysrun_drop( raised );
    }
    return fd;
}

/* The place of an entry that is not the machine root's, for an elevated client: every step with rights that the user has or could
 * take. Links are followed, whosever they are, since nothing on the way uses more than that. Returns 0, or -1 for the plain
 * call with the user's rights. The group is not raised; errno is kept. */
static int find_users_place( const char *path, int follow, struct place *place )
{
    char rest[PATH_MAX], target[PATH_MAX];
    int cur, next, fd, links = 0, err = errno, ret = -1;
    struct stat st;

    if (!*path || strlen( path ) >= sizeof(rest)) return -1;
    if ((cur = open( *path == '/' ? "/" : ".", PLACE_DIR )) == -1) goto done;
    strcpy( rest, path );
    for (;;)
    {
        char *name = rest + strspn( rest, "/" ), *end = name + strcspn( name, "/" ), *tail = end + strspn( end, "/" );
        size_t len = end - name;
        int last = !*tail;

        place->slash = last && *end;
        if (len > NAME_MAX) goto done;
        memcpy( place->leaf, name, len );
        place->leaf[len] = 0;
        if (!len) strcpy( place->leaf, "." );
        if (!len || (last && !strcmp( place->leaf, "." ))) break;
        if ((fd = open_entry( cur, place->leaf, O_PATH | O_NOFOLLOW | O_CLOEXEC )) == -1)
        {
            if (last && errno == ENOENT) break;  /* to be made */
            goto done;
        }
        if (fstat( fd, &st )) { close( fd ); goto done; }
        if (last && (!S_ISLNK( st.st_mode ) || (!follow && !place->slash))) { close( fd ); break; }
        if (S_ISLNK( st.st_mode ))
        {
            ssize_t size = ++links > 40 ? -1 : readlinkat( fd, "", target, sizeof(target) );

            close( fd );
            if (size <= 0 || size + strlen( end ) >= sizeof(target)) goto done;
            strcpy( target + size, end );
            strcpy( rest, target );
            next = rest[0] == '/' ? open( "/", PLACE_DIR ) : dup( cur );
        }
        else
        {
            next = fd;
            memmove( rest, tail, strlen( tail ) + 1 );
        }
        close( cur );
        if ((cur = next) == -1) goto done;
    }
    place->dir = cur;
    cur = -1;
    ret = 0;
done:
    if (cur != -1) close( cur );
    errno = err;
    return ret;
}

/* Which of the server's descriptors sysrun_open opened with the group: only for these does a change through the handle (mode,
 * attributes, rename, removal) use more than the user's rights. A file that was opened over a user's link is known by its
 * real name afterwards, so the name cannot tell. SYSRUN_FD_USERS: opened by an elevated client elsewhere. */
static unsigned char *in_place;
static int in_place_size;

void sysrun_note_fd( int fd, int ok )
{
    unsigned char *new;
    int size;

    if (!sysrun_active || fd < 0) return;
    if (fd >= in_place_size)
    {
        if (!ok) return;
        size = max( fd + 1, in_place_size + 256 );
        if (!(new = realloc( in_place, size ))) return;
        memset( new + in_place_size, 0, size - in_place_size );
        in_place = new;
        in_place_size = size;
    }
    in_place[fd] = ok;
}

int sysrun_get_fd_note( int fd )
{
    return fd >= 0 && fd < in_place_size ? in_place[fd] : 0;
}

int sysrun_fd_in_place( int fd )
{
    return sysrun_get_fd_note( fd ) == SYSRUN_FD_MACHINE;
}

/* the same for a name: an open file that was named by a link is known by the link's own name, and a rename or removal is the link's,
 * wherever it leads. So its place counts then, not that of the file */
int sysrun_get_name_note( const char *path )
{
    struct place place;

    if (!is_elevated_client()) return 0;
    if (!raise_for_place( path, 0, &place )) return SYSRUN_FD_USERS;
    drop_place( &place );
    return SYSRUN_FD_MACHINE;
}

/* The name that the server keeps of an open file is made after the open, and somebody may have exchanged a folder on the way in between:
 * it is good for the group (SYSRUN_FD_MACHINE) only if it leads straight to this very file. A later exchange does no harm, because
 * the name has no link on the way. An entry that is a link is renamed and removed itself, whatever it leads to. One that is the file
 * itself also asks how the file was opened: over a user's link it stays with the user's rights, although its real name is good. */
int sysrun_check_name( const char *path, int fd )
{
    struct stat st, st_fd;
    struct place place;
    int ok;

    if (!is_elevated_client()) return 0;
    if (!raise_for_place( path, 0, &place )) return SYSRUN_FD_USERS;
    ok = !fstatat( place.dir, place.leaf, &st, AT_SYMLINK_NOFOLLOW ) && (S_ISLNK( st.st_mode ) || sysrun_fd_in_place( fd )) &&
         !fstat( fd, &st_fd ) && !fstatat( place.dir, place.leaf, &st, 0 ) && st.st_dev == st_fd.st_dev && st.st_ino == st_fd.st_ino;
    drop_place( &place );
    return ok ? SYSRUN_FD_MACHINE : SYSRUN_FD_USERS;
}

int sysrun_raise_for_fd( int fd )
{
    return sysrun_fd_in_place( fd ) ? sysrun_raise_for_current() : 0;
}

enum machine_op { MACHINE_MKDIR, MACHINE_CREATE, MACHINE_UNLINK, MACHINE_RMDIR };

/* one operation on an entry of a machine-root folder as admins_user; *done is 0 when the place is not such a folder (then
 * nothing was tried) */
static int machine_folder_op( enum machine_op op, const struct place *place, int flags, mode_t mode, int *done )
{
    int ret = -1, err = errno;
    struct stat st;

    *done = !fstat( place->dir, &st ) && sysrun_is_machine_folder( &st ) && strcmp( place->leaf, "." );
    errno = err;
    if (!*done) return -1;
    if (set_file_uid( admins_uid ))
    {
        switch (op)
        {
        case MACHINE_MKDIR:  ret = mkdirat( place->dir, place->leaf, mode ); break;
        case MACHINE_CREATE: ret = openat( place->dir, place->leaf, flags | O_CREAT | O_EXCL, mode ); break;
        case MACHINE_UNLINK: ret = unlinkat( place->dir, place->leaf, 0 ); break;
        case MACHINE_RMDIR:  ret = unlinkat( place->dir, place->leaf, AT_REMOVEDIR ); break;
        }
        err = errno;
        restore_file_uid();
    }
    else err = EACCES;  /* never made as the user instead */
    errno = err;
    return ret;
}

/* A move or a hard link keeps the owner, as on Windows, and the user can go on changing the file (N1 of the design). The
 * log is to show whether common installers do that. At most 200 lines for each server. */
void sysrun_log_user_file( const struct stat *st, const char *name, int link )
{
    static unsigned int lines;
    struct place place;
    struct stat st_dir;
    char text[512];
    int ok;
    size_t i;

    if (!sysrun_active || !current || !sysrun_process_privileged( current->process ) || lines >= 200 || !st->st_uid ||
        st->st_uid == admins_uid || st->st_uid == session0_hive_owner()) return;
    if (!raise_for_place( name, 0, &place )) return;
    ok = !fstat( place.dir, &st_dir ) && sysrun_is_machine_folder( &st_dir );
    drop_place( &place );
    if (!ok) return;
    lines++;
    for (i = 0; name[i] && i < sizeof(text) - 1; i++) text[i] = (unsigned char)name[i] < 32 || name[i] == 127 ? '?' : name[i];
    text[i] = 0;
    fprintf( stderr, "wineserver: an elevated program %s a %s of a user's (uid %u) into the machine root, it stays theirs: %s\n",
             link ? "linked" : "moved", S_ISDIR( st->st_mode ) ? "folder" : "file", (unsigned int)st->st_uid, text );
}

/* A file that admins_user owns and that only its owner may open so (an elevated program locked it): opened again as its
 * owner, through the inode that was looked at. */
static int open_as_owner( const struct place *place, int flags )
{
    char name[32];
    struct stat st;
    int fd, ret = -1;

    if ((fd = openat( place->dir, place->leaf, O_PATH | O_CLOEXEC | O_NOFOLLOW )) != -1)
    {
        if (!fstat( fd, &st ) && (S_ISREG( st.st_mode ) || S_ISDIR( st.st_mode )) && path_fd_is_safe( fd, &st ) &&
            sysrun_owns_for_current( &st ) && set_file_uid( admins_uid ))
        {
            snprintf( name, sizeof(name), "/proc/self/fd/%d", fd );
            ret = open( name, flags & ~O_NOFOLLOW );
            sysrun_owner_drop( 1 );
        }
        close( fd );
    }
    if (ret == -1) errno = EACCES;
    return ret;
}

int sysrun_mkdir( const char *path, mode_t mode )
{
    struct place place;
    int ret, done;

    if (session0_server)
    {
        if (find_session0_place( path, 0, &place )) return -1;
        ret = mkdirat( place.dir, place.leaf, mode );
        close_place( &place );
        return ret;
    }
    if (!raise_for_place( path, 0, &place ))
    {
        /* with the group all the same where the user may make it: it then has that group, for a descriptor that is set later */
        int raised;

        if (!is_elevated_client() || find_users_place( path, 0, &place )) return mkdir( path, mode );
        raised = user_can_change_folder( place.dir ) ? sysrun_raise() : 0;
        ret = mkdirat( place.dir, place.leaf, mode );
        sysrun_drop( raised );
        close_place( &place );
        return ret;
    }
    ret = machine_folder_op( MACHINE_MKDIR, &place, 0, mode, &done );
    if (!done) ret = mkdirat( place.dir, place.leaf, mode );
    drop_place( &place );
    return ret;
}

/* unlink or rmdir with the group: in a sticky folder only an entry's owner or the folder's, admins_user, may remove it */
static int remove_in_place( const struct place *place, int is_dir )
{
    int ret, done;

    if (place->slash && !is_dir)
    {
        errno = ENOTDIR;
        return -1;
    }
    ret = unlinkat( place->dir, place->leaf, is_dir ? AT_REMOVEDIR : 0 );
    if (ret == -1 && errno == EPERM)
    {
        ret = machine_folder_op( is_dir ? MACHINE_RMDIR : MACHINE_UNLINK, place, 0, 0, &done );
        if (!done) errno = EPERM;
    }
    return ret;
}

/* The file of a handle that is removed when it is closed; the client may be gone. For one that was opened with the group, and
 * only while its name still leads to it. Returns 0 when this is not such a place: the user's rights decide then. In session 0
 * for every file, and nothing else is tried. */
int sysrun_remove_closed( const char *path, int note, dev_t dev, ino_t ino, int link )
{
    struct place place;
    struct stat st, st_target;
    int raised;

    if (session0_server)
    {
        if (find_session0_place( path, 0, &place )) return 1;  /* a user's link is there now: the file is another one or out of reach */
        /* The entry itself, or a link of ours that was opened for what it leads to: the link goes, as elsewhere. The folder is found anew by
         * the kept name, by the same rule as at the open, and the look and the removal go through the one descriptor. The file is still open
         * (is_open_until_removed), so the inode's number is nobody else's. Somebody who can change the folder may still put another entry
         * there between the two: then that one goes, and it can only be one of the same folder; where several users write (/tmp,
         * C:\ProgramData), it can be another user's entry of the same name */
        if (!fstatat( place.dir, place.leaf, &st, AT_SYMLINK_NOFOLLOW ) &&
            ((st.st_dev == dev && st.st_ino == ino) ||
             (S_ISLNK( st.st_mode ) && !fstatat( place.dir, place.leaf, &st_target, 0 ) && st_target.st_dev == dev && st_target.st_ino == ino)))
            unlinkat( place.dir, place.leaf, S_ISDIR( st.st_mode ) ? AT_REMOVEDIR : 0 );
        close_place( &place );
        return 1;
    }
    if (note == SYSRUN_FD_USERS)
    {
        if (find_users_place( path, 0, &place )) return 0;
        if ((raised = user_can_change_folder( place.dir ) ? sysrun_raise() : 0) &&
            !fstatat( place.dir, place.leaf, &st, 0 ) && st.st_dev == dev && st.st_ino == ino)
            unlinkat( place.dir, place.leaf, S_ISDIR( st.st_mode ) && !link ? AT_REMOVEDIR : 0 );
        sysrun_drop( raised );
        close_place( &place );
        return raised;
    }
    if (note != SYSRUN_FD_MACHINE || !(raised = sysrun_raise())) return 0;
    if (find_place( path, 0, &place ))
    {
        sysrun_drop( raised );
        return 0;
    }
    /* (the name of a link stands for the link, the inode is that of what it leads to) */
    if (!fstatat( place.dir, place.leaf, &st, 0 ) && st.st_dev == dev && st.st_ino == ino)
        remove_in_place( &place, S_ISDIR( st.st_mode ) && !link );
    drop_place( &place );
    return 1;
}

/* Whether sysrun_remove_closed may remove the file of an elevated program, by the rights on its folder. Where that says no, the
 * user's rights decide. (An entry of root's in a sticky folder of the machine's counts as removable, and is not.) */
int sysrun_can_remove( const char *path, int note )
{
    struct place place;
    struct stat st;
    int raised, ret;

    if (note == SYSRUN_FD_USERS)
    {
        if (find_users_place( path, 0, &place )) return 0;
        ret = !fstat( place.dir, &st ) && st.st_uid == user_uid;
        close_place( &place );
        return ret;
    }
    if (note != SYSRUN_FD_MACHINE || !(raised = sysrun_raise())) return 0;
    if (find_place( path, 0, &place ))
    {
        sysrun_drop( raised );
        return 0;
    }
    ret = !faccessat( place.dir, ".", W_OK | X_OK, AT_EACCESS );
    drop_place( &place );
    return ret;
}

/* rmdir or unlink of an entry that is not the machine root's */
static int remove_as_user( const char *path, int is_dir )
{
    int ret = is_dir ? rmdir( path ) : unlink( path ), raised;
    struct place place;

    if (ret == -1 && errno == EACCES && is_elevated_client() && !find_users_place( path, 0, &place ))
    {
        if ((raised = user_can_change_folder( place.dir ) ? sysrun_raise() : 0))
            ret = unlinkat( place.dir, place.leaf, is_dir ? AT_REMOVEDIR : 0 );
        sysrun_drop( raised );
        close_place( &place );
    }
    return ret;
}

int sysrun_rmdir( const char *path )
{
    struct place place;
    int ret;

    if (session0_server) return remove_in_session0( path, 1 );
    if (!raise_for_place( path, 0, &place )) return remove_as_user( path, 1 );
    ret = remove_in_place( &place, 1 );
    drop_place( &place );
    return ret;
}

static int open_as_user( const char *path, int flags, mode_t mode )
{
    int ret = open( path, flags, mode );

    /* another user's file in a sticky folder, opened to read by a program that would make it if it were not there:
     * fs.protected_regular refuses that with O_CREAT */
    if (ret == -1 && errno == EACCES && sysrun_active && (flags & O_CREAT) && !(flags & (O_ACCMODE | O_EXCL | O_TRUNC)) &&
        (ret = open( path, flags & ~O_CREAT )) == -1) errno = EACCES;
    return ret;
}

/* For an elevated client, an entry that is not the machine root's: a new file gets the system group (as sysrun_mkdir), and one that
 * the user owns opens also when its mode has rights for that group only */
static int open_in_users_place( const char *path, int flags, mode_t mode )
{
    int ret = -1, fd, raised, tries;
    struct place place;
    char name[32];
    struct stat st;

    if (find_users_place( path, !(flags & O_NOFOLLOW), &place ) || (place.slash && (flags & O_CREAT)))
        return open_as_user( path, flags, mode );
    for (tries = 0; tries < 3; tries++)
    {
        if (!(flags & O_EXCL) || !(flags & O_CREAT))
        {
            ret = openat( place.dir, place.leaf, (flags & ~O_CREAT) | O_NOFOLLOW | (place.slash ? O_DIRECTORY : 0) );
            if (ret == -1 && errno == EACCES &&
                (fd = open_entry( place.dir, place.leaf, O_PATH | O_NOFOLLOW | O_CLOEXEC )) != -1)
            {
                if (!fstat( fd, &st ) && st.st_uid == user_uid && (S_ISREG( st.st_mode ) || S_ISDIR( st.st_mode )) &&
                    path_fd_is_safe( fd, &st ))
                {
                    snprintf( name, sizeof(name), "/proc/self/fd/%d", fd );
                    raised = sysrun_raise();
                    ret = open( name, flags & ~(O_CREAT | O_NOFOLLOW) );
                    sysrun_drop( raised );
                }
                close( fd );
                if (ret == -1) errno = EACCES;
            }
            if (ret != -1 || errno != ENOENT || !(flags & O_CREAT)) break;
        }
        raised = user_can_change_folder( place.dir ) ? sysrun_raise() : 0;
        ret = openat( place.dir, place.leaf, flags | O_CREAT | O_EXCL | O_NOFOLLOW, mode );
        sysrun_drop( raised );
        if (ret != -1 || errno != EEXIST || (flags & O_EXCL)) break;
    }
    if (ret != -1 && (flags & O_PATH) && !(flags & O_NOFOLLOW) && !fstat( ret, &st ) && S_ISLNK( st.st_mode ))
    {
        close( ret );
        ret = -1;
        errno = ELOOP;
    }
    close_place( &place );
    return ret;
}

int sysrun_open( const char *path, int flags, mode_t mode )
{
    const int no_link = (flags & O_PATH) && !(flags & O_NOFOLLOW);
    struct place place;
    struct stat st;
    int ret = -1, done, tries;

    if (session0_server) return open_in_session0( path, flags, mode );
    if (!raise_for_place( path, !(flags & O_NOFOLLOW), &place ))
    {
        const int elevated = is_elevated_client();

        ret = elevated ? open_in_users_place( path, flags, mode ) : open_as_user( path, flags, mode );
        sysrun_note_fd( ret, elevated ? SYSRUN_FD_USERS : 0 );
        return ret;
    }
    flags |= O_NOFOLLOW;  /* a link was followed already: one that is there now has been put there since */
    if (place.slash && (flags & O_CREAT)) errno = EISDIR;  /* as open() */
    else if (flags & O_CREAT)
    {
        /* what is there is opened without O_CREAT (fs.protected_regular refuses that on another user's file in a sticky
         * folder); what is not is made, and only made, as admins_user */
        for (tries = 0; tries < 3; tries++)
        {
            if (!(flags & O_EXCL))
            {
                if ((ret = openat( place.dir, place.leaf, flags & ~O_CREAT )) != -1 || errno != ENOENT) break;
            }
            ret = machine_folder_op( MACHINE_CREATE, &place, flags, mode, &done );
            if (!done)
            {
                ret = openat( place.dir, place.leaf, flags, mode );
                break;
            }
            if (ret != -1 || errno != EEXIST || (flags & O_EXCL)) break;
        }
    }
    else ret = openat( place.dir, place.leaf, flags | (place.slash ? O_DIRECTORY : 0) );
    if (ret == -1 && errno == EACCES && !(flags & O_EXCL)) ret = open_as_owner( &place, flags & ~O_CREAT );
    if (ret != -1 && no_link && !fstat( ret, &st ) && S_ISLNK( st.st_mode ))
    {
        close( ret );
        ret = -1;
        errno = ELOOP;
    }
    drop_place( &place );
    sysrun_note_fd( ret, SYSRUN_FD_MACHINE );
    return ret;
}

/* One end of a rename or hard link: with the group where it may be used and the caller says that the name is good (ok), else
 * a folder the user could change an entry of. The group is not raised. Returns 0, or -1 with errno */
static int find_end( const char *path, int ok, struct place *place, int *with_group )
{
    if ((*with_group = ok && raise_for_place( path, 0, place )))
    {
        sysrun_drop( 1 );
        return 0;
    }
    errno = EACCES;
    if (find_users_place( path, 0, place )) return -1;
    if (user_can_change_folder( place->dir )) return 0;
    close( place->dir );
    errno = EACCES;
    return -1;
}

static int rename_or_link( const char *old, int old_ok, const char *new, int new_ok, int is_link )
{
    struct place from, to;
    int from_group, to_group, ret = -1, err;
    struct stat st, st_dir;

    if (session0_server) return rename_or_link_in_session0( old, new, is_link );
    if (!is_elevated_client()) return is_link ? link( old, new ) : rename( old, new );
    if (find_end( old, old_ok, &from, &from_group )) return -1;
    if (find_end( new, new_ok, &to, &to_group ))
    {
        err = errno;
        close( from.dir );
        errno = err;
        return -1;
    }
    /* a link to a file that the user may not change would let the group's rights decide (fs.protected_hardlinks) */
    if (is_link && !from_group && !fstatat( from.dir, from.leaf, &st, AT_SYMLINK_NOFOLLOW ) && st.st_uid != user_uid &&
        faccessat( from.dir, from.leaf, R_OK | W_OK, AT_EACCESS | AT_SYMLINK_NOFOLLOW ))
        err = EPERM;
    else
    {
        int raised = sysrun_raise();

        ret = is_link ? linkat( from.dir, from.leaf, to.dir, to.leaf, 0 ) : renameat( from.dir, from.leaf, to.dir, to.leaf );
        err = errno;
        /* in a sticky folder only an entry's owner or the folder's may rename it, and fs.protected_hardlinks lets only its owner
         * link a file that is read-only for the others: as admins_user, between two folders of the machine root */
        if (ret == -1 && err == EPERM && raised && from_group && to_group &&
            !fstat( from.dir, &st_dir ) && sysrun_is_machine_folder( &st_dir ) &&
            !fstat( to.dir, &st_dir ) && sysrun_is_machine_folder( &st_dir ) && set_file_uid( admins_uid ))
        {
            ret = is_link ? linkat( from.dir, from.leaf, to.dir, to.leaf, 0 ) : renameat( from.dir, from.leaf, to.dir, to.leaf );
            err = errno;
            restore_file_uid();
        }
        sysrun_drop( raised );
    }
    close( from.dir );
    close( to.dir );
    errno = err;
    return ret;
}

/* old_ok, new_ok: whether that name may be used with the group at all. The name of an open file is good only when the file was
 * opened with it (sysrun_fd_in_place) */
int sysrun_rename( const char *old, int old_ok, const char *new, int new_ok )
{
    return rename_or_link( old, old_ok, new, new_ok, 0 );
}

int sysrun_link( const char *old, int old_ok, const char *new, int new_ok )
{
    return rename_or_link( old, old_ok, new, new_ok, 1 );
}

int sysrun_unlink( const char *path )
{
    struct place place;
    int ret;

    if (session0_server) return remove_in_session0( path, 0 );
    if (!raise_for_place( path, 0, &place )) return remove_as_user( path, 0 );
    ret = remove_in_place( &place, 0 );
    drop_place( &place );
    return ret;
}

/* name lookups of the same paths (B28): a directory only the system group can search hides its files' names from
 * the user's rights, so a file opened there had no name and could not be renamed */
static int stat_path( int dir, const char *path, struct stat *st, int follow )
{
    struct place place;
    int ret, cwd = -1, base = base_ok;

    /* (a name relative to an open folder: the server's own folder is not used for anything else in a request) */
    if (dir != AT_FDCWD && *path != '/' && (sysrun_active || session0_server))
    {
        if ((cwd = open( ".", O_PATH | O_DIRECTORY | O_CLOEXEC )) == -1) return -1;
        if (fchdir( dir )) { close( cwd ); return -1; }
        base_ok = sysrun_fd_in_place( dir );
        dir = AT_FDCWD;
    }
    if (session0_server)
    {
        if (!(ret = find_session0_place( path, follow, &place )))
        {
            ret = fstatat( place.dir, place.leaf, st, AT_SYMLINK_NOFOLLOW );
            if (!ret && ((follow && S_ISLNK( st->st_mode )) || (place.slash && !S_ISDIR( st->st_mode ))))
            {
                errno = S_ISLNK( st->st_mode ) ? ELOOP : ENOTDIR;
                ret = -1;
            }
            close_place( &place );
        }
    }
    else if (!raise_for_place( path, follow, &place ))
    {
        ret = fstatat( dir, path, st, follow ? 0 : AT_SYMLINK_NOFOLLOW );
        if (ret == -1 && errno == EACCES && is_elevated_client() && !find_users_place( path, follow, &place ))
        {
            int fd = open_entry( place.dir, place.leaf, O_PATH | O_NOFOLLOW | O_CLOEXEC );

            if (fd != -1)
            {
                ret = fstat( fd, st );
                close( fd );
            }
            close_place( &place );
        }
    }
    else
    {
        ret = fstatat( place.dir, place.leaf, st, AT_SYMLINK_NOFOLLOW );
        if (!ret && ((follow && S_ISLNK( st->st_mode )) || (place.slash && !S_ISDIR( st->st_mode ))))
        {
            errno = S_ISLNK( st->st_mode ) ? ELOOP : ENOTDIR;
            ret = -1;
        }
        drop_place( &place );
    }
    if (cwd != -1)
    {
        int err = errno;
        if (fchdir( cwd )) fatal_error( "cannot return to the server's folder: %s\n", strerror( errno ));
        close( cwd );
        base_ok = base;
        errno = err;
    }
    return ret;
}

int sysrun_stat( const char *path, struct stat *st )
{
    return stat_path( AT_FDCWD, path, st, 1 );
}

int sysrun_lstat( const char *path, struct stat *st )
{
    return stat_path( AT_FDCWD, path, st, 0 );
}

int sysrun_fstatat( int dir, const char *path, struct stat *st, int flags )
{
    return stat_path( dir, path, st, !(flags & AT_SYMLINK_NOFOLLOW) );
}

char *sysrun_realpath( const char *path )
{
    char name[32], dir[PATH_MAX], *ret = NULL;
    struct place place;
    struct stat st;
    int raised = 0, fd;
    ssize_t size;

    if (session0_server)
    {
        if (find_session0_place( path, 1, &place )) return NULL;
    }
    else if (!(raised = raise_for_place( path, 1, &place )))
    {
        if ((ret = realpath( path, NULL )) || errno != EACCES || !is_elevated_client() || find_users_place( path, 1, &place )) return ret;
    }
    snprintf( name, sizeof(name), "/proc/self/fd/%d", place.dir );
    fd = raised || session0_server ? openat( place.dir, place.leaf, O_PATH | O_NOFOLLOW | O_CLOEXEC ) : open_entry( place.dir, place.leaf, O_PATH | O_NOFOLLOW | O_CLOEXEC );
    if (fd != -1 && !fstat( fd, &st ) && (size = readlink( name, dir, sizeof(dir) - 1 )) > 0)
    {
        dir[size] = 0;
        if (!strcmp( place.leaf, "." )) ret = strdup( dir );
        else if (asprintf( &ret, "%s%s%s", dir, dir[1] ? "/" : "", place.leaf ) == -1) ret = NULL;
    }
    if (fd != -1) close( fd );
    if (raised) drop_place( &place );
    else close_place( &place );
    return ret;
}
