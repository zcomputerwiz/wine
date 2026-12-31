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

#ifndef __WINE_SERVER_SYSRUN_H
#define __WINE_SERVER_SYSRUN_H

#include <sys/types.h>
#include <sys/socket.h>
/* the launcher configuration the server reads (sysrun.c) and whose generation the lab tracks (wex_e1lab_sysrun.c) */
#define SYSRUN_CONF "/etc/wineexplorer/sysrun.conf"

/* Linux pidfd socket options (6.5) and control message, for C libraries older than the kernel */
#ifndef SO_PASSPIDFD
#define SO_PASSPIDFD 76
#endif
#ifndef SO_PEERPIDFD
#define SO_PEERPIDFD 77
#endif
#ifndef SCM_PIDFD
#define SCM_PIDFD 0x04
#endif

struct process;

/* Set only for a server that the setgid wex-sysrun launcher started (saved gid = the group of the root-owned
 * /etc/wineexplorer/sysrun.conf) and whose configuration names a machine root. Otherwise every function below
 * does nothing and the server behaves as stock Wine. */
extern int sysrun_active;

extern void sysrun_init(void);
#define SYSRUN_FS_PROC  0x9fa0      /* PROC_SUPER_MAGIC */
#define SYSRUN_FS_SYSFS 0x62656572  /* SYSFS_MAGIC */
#define SYSRUN_FS_TMPFS 0x01021994  /* TMPFS_MAGIC */
extern unsigned int sysrun_fs_type( int fd, unsigned long *flags );
extern const char *sysrun_machine_root(void);

/* One key from the shared protected sysrun.conf reader. */
enum sysrun_conf
{
    SYSRUN_CONF_ABSENT,   /* no file, or no line for the key in a valid file */
    SYSRUN_CONF_VALUE,    /* exactly one line with a value that fits */
    SYSRUN_CONF_INVALID   /* unsafe/unreadable file, bad syntax, duplicate key or value too long */
};
extern enum sysrun_conf sysrun_conf_get( const char *key, char *value, size_t size );
extern gid_t sysrun_group(void);
extern void sysrun_protect_server(void);  /* session 0's server: not dumpable */

/* raise the effective group to the system group; returns 1 if it was raised, to be passed to sysrun_drop() */
extern int sysrun_raise(void);
extern void sysrun_drop( int raised );

/* does this client run with the system group (SO_PEERCRED at connect time; a child has its maker's record)? */
extern int sysrun_process_privileged( const struct process *process );
/* the system role's authority: started over the system role connection, SYSTEM's primary token, SeTcbPrivilege */
extern int sysrun_process_is_tcb_system( struct process *process );
/* is this a Safe Mode start (the root-owned boot mode file)? */
extern int sysrun_boot_mode(void);  /* WEX_BOOT_* */
extern int sysrun_safe_boot(void);
extern int sysrun_raise_for_current(void);

/* The system role (C3). Only while sysrun is active and elevation is enforced; otherwise these do nothing. */
struct fd;
struct thread;

/* a new process: protect it with the descriptor of its token (system and service accounts), and decide
 * whether the connection with the system group is a root process that waits for its image check */
extern int sysrun_process_created( struct process *process, int is_root );
/* a new thread of a protected process gets the descriptor of its process */
extern int sysrun_thread_created( struct thread *thread );
/* the main image of a process was mapped: verify it, and give a verified system group root process the SYSTEM token */
extern void sysrun_main_image( struct process *process, struct fd *fd );
/* does the process have the system role (a SYSTEM token and the descriptor of a system process)? */
extern int sysrun_process_is_system( struct process *process );
/* is the process the elevation broker: the system role, verified from the mapped machine-root
 * system32/wexelevate.exe (production image name only), with its SYSTEM primary token? */
extern int sysrun_process_is_broker( struct process *process );
/* S6 lab sideband, compiled out unless WEX_E1S6_TRANSPORT_TEST is defined. */
extern int sysrun_e1s6_endorse( const void *data, unsigned int size );
#ifdef WEX_E1S6_TRANSPORT_TEST
extern int sysrun_get_s6_generations( struct process *process, unsigned long long *server_gen, unsigned long long *broker_gen );
extern int sysrun_get_root_generation( unsigned long long *root_gen );
extern int sysrun_get_policy_generation( unsigned long long *policy_gen );
extern int registry_get_prefix_id( unsigned char prefix_id[16] );
#endif
/* are the desktop rules of the secure desktop (reserved names, cross-desktop access) in force? */
extern int sysrun_desktops_enforced(void);
/* access check of a request that names another process or thread by id instead of by handle */
extern int sysrun_check_process_access( struct process *target, unsigned int access );

/* Elevated programs' files in the machine root belong to the account admins_user (docs/ELEVATED_FILE_OWNERSHIP.md):
 * its uid, (uid_t)-1 when there is none, in a user's server and in session 0's */
extern uid_t sysrun_admins_uid(void);
/* is this a file or folder of that account in the machine root, which an elevated client may change as its owner? */
struct stat;
extern int sysrun_owns_for_current( const struct stat *st );
/* is this a folder of the machine root: the system group's, and root's, that account's or session 0's? */
extern int sysrun_is_machine_folder( const struct stat *st );
extern int sysrun_is_drive_c( const struct stat *st );
/* root, admins_user or session 0's account (and session 0's own uid in its server) */
extern int sysrun_is_trusted_owner( uid_t uid );
/* that owner, on a volume of this system: a file the system wrote (stored descriptors, step 3) */
extern int sysrun_owner_says_system( int fd, const struct stat *st );
/* the file system uid becomes that account's for a change by its owner; returns 1 for sysrun_owner_drop() */
extern int sysrun_owner_raise( int fd, const struct stat *st );
extern void sysrun_owner_drop( int raised );
/* an elevated program moved or linked a file of the user's own into the machine root: say so in the log */
extern void sysrun_log_user_file( const struct stat *st, const char *name, int link );

/* BXSRV-37: which of the server's descriptors were opened with the system group. A change through any other has the user's
 * rights only. A descriptor that does not come from sysrun_open has to be noted as 0: the number may have been used before */
#define SYSRUN_FD_MACHINE 1  /* opened with the group, in the machine root */
#define SYSRUN_FD_USERS   2  /* opened for an elevated program elsewhere */
extern void sysrun_note_fd( int fd, int note );
extern int sysrun_get_fd_note( int fd );
extern int sysrun_get_name_note( const char *path );
extern int sysrun_check_name( const char *path, int fd );
extern int sysrun_fd_in_place( int fd );
extern int sysrun_raise_for_fd( int fd );
/* the server's folder is now an open one, for names relative to it: was that opened with the system group? */
extern void sysrun_set_base( int ok );

/* file operations on a Unix path, run with the system group if the requesting client has it and the path leads into the machine
 * root without a user's link (BXSRV-37) */
extern int sysrun_mkdir( const char *path, mode_t mode );
extern int sysrun_rmdir( const char *path );
extern int sysrun_open( const char *path, int flags, mode_t mode );
/* for a program of session 0 that wants to remove a link of a user's: the link itself */
extern int sysrun_open_link( const char *path );
extern int sysrun_rename( const char *old, int old_ok, const char *new, int new_ok );
extern int sysrun_link( const char *old, int old_ok, const char *new, int new_ok );
extern int sysrun_unlink( const char *path );
/* the same for a file that is removed when it is closed; link: the name is a link that goes itself */
extern int sysrun_remove_closed( const char *path, int note, dev_t dev, ino_t ino, int link );
/* whether that will be possible, for a file of an elevated program */
extern int sysrun_can_remove( const char *path, int note );
extern int sysrun_stat( const char *path, struct stat *st );
extern int sysrun_lstat( const char *path, struct stat *st );
extern int sysrun_fstatat( int dir, const char *path, struct stat *st, int flags );
extern char *sysrun_realpath( const char *path );

#endif  /* __WINE_SERVER_SYSRUN_H */
