/*
 * Client side of the wexsys system role: the setgid launcher and the checks of the server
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
 * Active only when the root-owned /etc/wineexplorer/sysrun.conf names a machine root and the setgid launcher
 * wex-sysrun is installed. Then the server (and wineboot --init) start through the launcher, and a client whose
 * own effective group is the system group only talks to a server that passes the check below. Otherwise this
 * file does nothing and Wine starts as stock.
 */

#if 0
#pragma makedep unix
#endif

#include "config.h"

#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <limits.h>
#include <pwd.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#ifdef HAVE_SYS_PRCTL_H
# include <sys/prctl.h>
#endif

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windef.h"
#include "winternl.h"
#include "unix_private.h"
#include "wine/wex_sysrun_conf.h"
#include "wine/wex_sysrun_peer.h"

#define SYSRUN_CONF     "/etc/wineexplorer/sysrun.conf"
#define SYSRUN_LAUNCHER "/usr/local/libexec/wineexplorer/wex-sysrun"

extern char **environ;

/* Both keys must come from one valid protected configuration snapshot. */
static BOOL read_config( char *group, size_t size )
{
    struct wex_sysrun_conf conf;
    char root[PATH_MAX];

    return wex_sysrun_conf_load( SYSRUN_CONF, &conf ) &&
           wex_sysrun_conf_get( &conf, "group", group, size ) == WEX_SYSRUN_CONF_VALUE &&
           wex_sysrun_conf_get( &conf, "machine_root", root, sizeof(root) ) == WEX_SYSRUN_CONF_VALUE &&
           root[0] == '/';
}

/* the group id of the system group, or -1 if there is no valid configuration */
static gid_t get_system_gid(void)
{
    static gid_t gid = (gid_t)-2;
    char group[64];
    struct group *gr;

    if (gid == (gid_t)-2)
    {
        gid = (gid_t)-1;
        if (read_config( group, sizeof(group) ) && (gr = getgrnam( group ))) gid = gr->gr_gid;
    }
    return gid;
}

const char *sysrun_other_prefix = NULL;
const char *sysrun_user_name = NULL;
const char *sysrun_shared_prefix = NULL;

/* A user's programs have ~/.wine as their prefix, whose drive C has links to the machine's folders, and the programs with the system
 * role in the user's session (elevated ones, services.exe, the broker) have the machine root. Each finds the rest in the other one
 * (get_drive_prefix in file.c). Nothing opens more than before: the server opens a name in the user's prefix with the user's rights,
 * whoever asks, and the machine root's modes hold for the user. A folder that a user makes in the root of C: is for every account, as on
 * Windows: it is made in a third place that is laid out like a prefix, "shared" in the machine root (setup-machine-root.sh). Session 0, whose own group is the system group, has no other prefix. */
void sysrun_init_other_prefix(void)
{
    struct wex_sysrun_conf conf;
    char root[PATH_MAX], *user = NULL, *dir = NULL;
    struct passwd *pwd;
    struct stat st;
    size_t len;

    if (!getuid() || get_system_gid() == (gid_t)-1 || getgid() == get_system_gid()) return;
    if (!(pwd = getpwuid( getuid() )) || pwd->pw_dir[0] != '/' || !pwd->pw_name[0]) return;
    if (!wex_sysrun_conf_load( SYSRUN_CONF, &conf ) ||
        wex_sysrun_conf_get( &conf, "machine_root", root, sizeof(root) ) != WEX_SYSRUN_CONF_VALUE || root[0] != '/') return;
    for (len = strlen( root ); len > 1 && root[len - 1] == '/'; len--) root[len - 1] = 0;
    if (asprintf( &user, "%s/.wine", pwd->pw_dir ) < 0) return;
    if (!strcmp( config_dir, user )) sysrun_other_prefix = strdup( root );
    else if (!strcmp( config_dir, root ) && strcasecmp( pwd->pw_name, "Public" ) && asprintf( &dir, "%s/drive_c/users/%s", user, pwd->pw_name ) >= 0)
    {
        if (!stat( dir, &st ) && S_ISDIR( st.st_mode ) && st.st_uid == getuid() && (sysrun_user_name = strdup( pwd->pw_name )))
        {
            sysrun_other_prefix = user;
            user = NULL;
        }
        free( dir );
    }
    free( user );
    if (sysrun_other_prefix && asprintf( &dir, "%s/shared/dosdevices/c:", root ) >= 0)
    {
        if (!stat( dir, &st ) && S_ISDIR( st.st_mode ))
        {
            dir[strlen( root ) + sizeof("/shared") - 1] = 0;
            sysrun_shared_prefix = dir;
        }
        else free( dir );
    }
}

/* does this process run with the system group as its effective group? */
BOOL sysrun_client_is_system(void)
{
    gid_t gid = get_system_gid();

    return gid != (gid_t)-1 && getegid() == gid && getgid() != gid;
}

/* does this process hold the system group, as its effective or its saved group? Native code may have switched its
 * effective group to the real one for a while and can switch back; dropping must see the saved one too (Codex
 * review, round 7) */
BOOL sysrun_client_holds_system(void)
{
    gid_t gid = get_system_gid();
#ifdef __linux__
    gid_t rgid, egid, sgid;

    if (gid == (gid_t)-1) return FALSE;
    if (getresgid( &rgid, &egid, &sgid )) return TRUE;  /* cannot tell: treat as held, so it is dropped */
    return rgid != gid && (egid == gid || sgid == gid);
#else
    return sysrun_client_is_system();
#endif
}

/* Can the server be started through the launcher? The configuration is valid, the launcher is installed
 * (root-owned, setgid) and the prefix is the one the launcher serves: the user's own ~/.wine. */
BOOL sysrun_launcher_usable(void)
{
    static int usable = -1;
    struct passwd *pwd;
    struct stat st;
    char *prefix;

    if (usable != -1) return usable;
    usable = 0;
    if (get_system_gid() == (gid_t)-1) return FALSE;
    if (lstat( SYSRUN_LAUNCHER, &st ) || !S_ISREG( st.st_mode ) || st.st_uid != 0 || !(st.st_mode & S_ISGID))
        return FALSE;  /* not installed: stock behavior, nothing to report */
    /* session 0's own programs (another account on the root-owned machine root) have no use for the launcher:
     * nothing to report for them */
    if (!stat( config_dir, &st ) && st.st_uid == 0 && getuid()) return FALSE;
    if (!(pwd = getpwuid( getuid() )) || pwd->pw_dir[0] != '/' || asprintf( &prefix, "%s/.wine", pwd->pw_dir ) < 0)
        return FALSE;
    if (strcmp( config_dir, prefix ))
        fprintf( stderr, "wine: WARNING: the prefix %s is not %s, the system role is not available for it\n",
                 config_dir, prefix );
    else
        usable = 1;
    free( prefix );
    return usable;
}

/* run the launcher in a mode, without arguments of the caller and with its environment (the launcher builds its own) */
int sysrun_spawn( const char *mode, pid_t *pid )
{
    char *argv[3] = { (char *)SYSRUN_LAUNCHER, (char *)mode, NULL };

    return posix_spawn( pid, SYSRUN_LAUNCHER, NULL, NULL, argv, environ );
}

void sysrun_warn_refused( const char *mode )
{
    fprintf( stderr, "wine: WARNING: the launcher %s refused to run %s, starting without the system role\n",
             SYSRUN_LAUNCHER, mode );
}

/* Is the process at the other end of the socket the system role server of this user? It has no write access
 * to the machine root unless it is raised, so the check is on the saved group: only a process that the launcher
 * started has the system group as its saved group, the account of elevated programs' files as its saved user and the
 * user's own ids otherwise (wine/wex_sysrun_peer.h, with the pidfd pin). The caller must run with the system group, so a server that a user started without the launcher
 * is never trusted. */
BOOL sysrun_server_ok( int fd )
{
    struct wex_sysrun_peer_rule rule;
    struct wex_sysrun_conf conf;

    wex_sysrun_conf_load( SYSRUN_CONF, &conf );
    rule.uid = getuid();
    rule.admins_uid = wex_sysrun_conf_admins_uid( &conf );
    rule.real_gid = getgid();
    rule.sys_gid = get_system_gid();
    rule.server_name = 0;
    return wex_sysrun_peer_ok( fd, &rule );
}

/* A process of the system role is not dumpable (it has the system group), so the user cannot ptrace it. A service
 * of another account has no system group, so it would be an ordinary dumpable process of the user: it marks itself
 * not dumpable first thing instead, and so do the processes it starts.
 * shortcut: the flag is set after the exec, so a process that attaches in that short window wins (LocalService and
 * NetworkService; a SYSTEM process keeps the saved group instead, below). There is no service-child mode in the
 * launcher. */
void sysrun_early_init(void)
{
#if defined(__linux__) && defined(HAVE_SYS_PRCTL_H)
    if (getenv( "WINESYSRUNSAVED" ))
    {
        /* B416: a per-session service's SYSTEM process keeps the system group as its saved group only. It had it as its
         * effective group as well through its exec, so the user could not attach to it at any moment; it gives that up now,
         * before anything of the prefix is loaded. Without the group as its effective group (an exec that did not keep it,
         * under no_new_privs for one) it would run on as an ordinary process of the user, open to the user's programs: it
         * ends instead */
        unsetenv( "WINESYSRUNSAVED" );
        if (getegid() == getgid() || !sysrun_lower_to_saved()) _exit( 1 );
    }
    if (!getenv( "WINESERVICENODUMP" )) return;
    prctl( PR_SET_DUMPABLE, 0, 0, 0, 0 );
    unsetenv( "WINESERVICENODUMP" );
#endif
}

/* The launcher's safe-shell (an administrator's elevated desktop in Safe Mode, docs/SAFE_MODE_ELEVATED_DESKTOP.md):
 * the second gate, before anything of the prefix is loaded. The desktop keeps the system group only with the full
 * token, which the server gives an administrator's programs in Safe Mode alone; otherwise it drops the group for good
 * now (and the server ends it once its image is mapped). */
void sysrun_safe_shell_gate(void)
{
    /* the server's rule for the group (token_keeps_system_group), not the token type: a Full token filtered with
     * LUA_TOKEN or narrowed otherwise does not keep it (Antigravity review, round 7) */
    sysrun_drop_group_if_lowered();
}

/* Gives up the system group as the effective group and keeps it as the saved group: the process has the user's access to
 * files, and the saved group alone keeps every program of the user from attaching to it (the kernel lets a user attach only
 * to a process whose real, effective and saved groups are all the user's). Not dumpable afterwards. FALSE when it fails: the
 * caller ends the process */
BOOL sysrun_lower_to_saved(void)
{
#if defined(__linux__) && defined(HAVE_SYS_PRCTL_H)
    gid_t gid = getgid(), sys = getegid(), r, e, s;

    if (sys == gid) return TRUE;
    return !prctl( PR_SET_DUMPABLE, 0, 0, 0, 0 ) && !setresgid( gid, gid, sys ) && !prctl( PR_SET_DUMPABLE, 0, 0, 0, 0 ) &&
           !getresgid( &r, &e, &s ) && r == gid && e == gid && s == sys;
#else
    return FALSE;
#endif
}

/* What a Windows child of this process keeps of the system group: the server's answer for the child's token (keep: 1 all of it,
 * 2 the saved group alone, 0 none; token_system_group_mode), never more than this process has itself. In the parent, before
 * the fork: the system group's id is looked up here, not in the child */
int sysrun_child_group( int keep )
{
    if (!sysrun_client_holds_system()) return SYSRUN_CHILD_PLAIN;
    if (!keep) return SYSRUN_CHILD_DROP;
    if (keep == 1 && sysrun_client_is_system()) return SYSRUN_CHILD_KEEP;
    return SYSRUN_CHILD_SAVED;
}

/* In the forked child, before the exec (mode: SYSRUN_CHILD_*). Returns FALSE if the child must not run. */
BOOL sysrun_prepare_child( int mode )
{
#if defined(__linux__) && defined(HAVE_SYS_PRCTL_H)
    gid_t gid = getgid(), e, s, sys;

    switch (mode)
    {
    case SYSRUN_CHILD_DROP:
        /* effective and saved group both become the real group: the child cannot get the system group back */
        if (setresgid( gid, gid, gid )) return FALSE;
        putenv( (char *)"WINESERVICENODUMP=1" );
        break;
    case SYSRUN_CHILD_SAVED:
        /* the system group as effective and saved group through the exec, so that the user cannot attach to the new
         * process at any moment; it gives up the effective one at its start (sysrun_early_init) */
        if (getresgid( &gid, &e, &s )) return FALSE;
        sys = e != gid ? e : s;
        if (sys == gid || setresgid( gid, sys, sys )) return FALSE;
        putenv( (char *)"WINESYSRUNSAVED=1" );
        break;
    default:
        if (prctl( PR_GET_DUMPABLE, 0, 0, 0, 0 ) == 0 && getuid() == geteuid() && getegid() == getgid())
            putenv( (char *)"WINESERVICENODUMP=1" );
        break;
    }
#else
    if (mode == SYSRUN_CHILD_DROP || mode == SYSRUN_CHILD_SAVED) return FALSE;
#endif
    return TRUE;
}
