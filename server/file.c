/*
 * Server-side file management
 *
 * Copyright (C) 1998 Alexandre Julliard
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
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#ifdef HAVE_UTIME_H
#include <utime.h>
#endif
#include <poll.h>

#ifdef __linux__
# include <sys/xattr.h>
#endif

#include "ntstatus.h"
#include "windef.h"
#include "winternl.h"

#include "file.h"
#include "handle.h"
#include "thread.h"
#include "request.h"
#include "process.h"
#include "security.h"
#include "sysrun.h"
#include "session0.h"
#include "e1s_profile.h"

static const WCHAR file_name[] = {'F','i','l','e'};

struct type_descr file_type =
{
    { file_name, sizeof(file_name) },   /* name */
    FILE_ALL_ACCESS,                    /* valid_access */
    {                                   /* mapping */
        FILE_GENERIC_READ,
        FILE_GENERIC_WRITE,
        FILE_GENERIC_EXECUTE,
        FILE_ALL_ACCESS
    },
};

struct file
{
    struct object       obj;            /* object header */
    struct fd          *fd;             /* file descriptor for this file */
    unsigned int        access;         /* file access (FILE_READ_DATA etc.) */
    mode_t              mode;           /* file stat.st_mode */
    uid_t               uid;            /* file stat.st_uid */
    struct list         kernel_object;  /* list of kernel object pointers */
};

static void file_dump( struct object *obj, int verbose );
static struct fd *file_get_fd( struct object *obj );
static struct security_descriptor *file_get_sd( struct object *obj );
static int file_set_sd( struct object *obj, const struct security_descriptor *sd, unsigned int set_info );
static int file_set_sd_mode( struct object *obj, const struct security_descriptor *sd, unsigned int set_info,
                             int unix_fd, const struct stat *st, mode_t *final );
static struct object *file_lookup_name( struct object *obj, struct unicode_str *name,
                                      unsigned int attr, struct object *root );
static struct object *file_open_file( struct object *obj, unsigned int access,
                                      unsigned int sharing, unsigned int options );
static struct list *file_get_kernel_obj_list( struct object *obj );
static void file_destroy( struct object *obj );

static enum server_fd_type file_get_fd_type( struct fd *fd );

static const struct object_ops file_ops =
{
    .size                = sizeof(struct file),
    .type                = &file_type,
    .dump                = file_dump,
    .get_fd              = file_get_fd,
    .get_sync            = default_fd_get_sync,
    .get_sd              = file_get_sd,
    .set_sd              = file_set_sd,
    .get_full_name       = default_fd_get_full_name,
    .lookup_name         = file_lookup_name,
    .open_file           = file_open_file,
    .get_kernel_obj_list = file_get_kernel_obj_list,
    .destroy             = file_destroy,
};

static const struct fd_ops file_fd_ops =
{
    .get_fd_type   = file_get_fd_type,
    .get_file_info = default_fd_get_file_info,
    .set_file_info = default_fd_set_file_info,
    .ioctl         = default_fd_ioctl,
    .queue_async   = default_fd_queue_async,
};

/* create a file from a file descriptor */
/* if the function fails the fd is closed */
struct file *create_file_for_fd( int fd, unsigned int access, unsigned int sharing )
{
    struct file *file;
    struct stat st;

    if (fstat( fd, &st ) == -1)
    {
        file_set_error();
        close( fd );
        return NULL;
    }

    if (!(file = alloc_object( &file_ops )))
    {
        close( fd );
        return NULL;
    }

    file->mode = st.st_mode;
    file->access = default_map_access( &file->obj, access );
    list_init( &file->kernel_object );
    if (!(file->fd = create_anonymous_fd( &file_fd_ops, fd, &file->obj,
                                          FILE_SYNCHRONOUS_IO_NONALERT )))
    {
        release_object( file );
        return NULL;
    }
    allow_fd_caching( file->fd );
    return file;
}

/* create a file by duplicating an fd object */
struct file *create_file_for_fd_obj( struct fd *fd, unsigned int access, unsigned int sharing )
{
    struct file *file;
    struct stat st;

    if (fstat( get_unix_fd(fd), &st ) == -1)
    {
        file_set_error();
        return NULL;
    }

    if ((file = alloc_object( &file_ops )))
    {
        file->mode = st.st_mode;
        file->access = default_map_access( &file->obj, access );
        list_init( &file->kernel_object );
        if (!(file->fd = dup_fd_object( fd, access, sharing, FILE_SYNCHRONOUS_IO_NONALERT )))
        {
            release_object( file );
            return NULL;
        }
        set_fd_user( file->fd, &file_fd_ops, &file->obj );
    }
    return file;
}

static struct object *create_file_obj( struct fd *fd, unsigned int access, mode_t mode )
{
    struct file *file = alloc_object( &file_ops );

    if (!file) return NULL;
    file->access  = access;
    file->mode    = mode;
    file->uid     = ~(uid_t)0;
    file->fd      = fd;
    list_init( &file->kernel_object );
    grab_object( fd );
    set_fd_user( fd, &file_fd_ops, &file->obj );
    return &file->obj;
}

int is_file_executable( const char *name )
{
    int len = strlen( name );
    return len >= 4 && (!strcasecmp( name + len - 4, ".exe") || !strcasecmp( name + len - 4, ".com" ));
}

/* B41: whether the descriptor's DACL has a deny entry */
static int sd_has_deny( const struct security_descriptor *sd )
{
    const struct acl *dacl;
    const struct ace *ace;
    unsigned int i;
    int present;

    if (!(dacl = sd_get_dacl( sd, &present )) || !present) return 0;
    for (i = 0, ace = ace_first( dacl ); i < dacl->count; i++, ace = ace_next( ace ))
        if (ace->type == ACCESS_DENIED_ACE_TYPE) return 1;
    return 0;
}

static void set_inherited_users( int unix_fd, mode_t users );

static struct object *create_file( struct fd *root, const char *nameptr, data_size_t len,
                                   struct unicode_str nt_name, unsigned int access,
                                   unsigned int sharing, unsigned int disposition,
                                   unsigned int options, unsigned int attrs,
                                   const struct security_descriptor *sd )
{
    struct object *obj = NULL;
    struct security_descriptor *stored = NULL;
    struct fd *fd;
    char *name;
    mode_t mode, wanted;
    int stored_root, is_new = 0, in_machine = 0, open_folder = 0, in_drive_c = 0;

    if (!len || ((nameptr[0] == '/') ^ !root) || (nt_name.len && ((nt_name.str[0] == '\\') ^ !root)))
    {
        set_error( STATUS_OBJECT_PATH_SYNTAX_BAD );
        return NULL;
    }
    if (!(name = mem_alloc( len + 1 ))) return NULL;
    memcpy( name, nameptr, len );
    name[len] = 0;

    /* WineExplorer stored descriptors: the supplied descriptor, or what a new entry inherits from a parent with a stored
     * one, is kept for read-back. In session 0 the new entry's mode is made from it as from a supplied one; in a user's
     * server the mode is made as before (step 3: an inherited DACL that does not name the user must not lock the user
     * out), and only the descriptor is kept */
    stored_root = root ? get_unix_fd( root ) : AT_FDCWD;
    if (stored_root == -1) clear_error();  /* open_fd reports a bad root itself */
    else if (stored_sd_create_wanted( stored_root, name, disposition, sd != NULL ))
    {
        if ((stored = stored_sd_for_create( stored_root, name, !!(options & FILE_DIRECTORY_FILE), sd )))
        {
            int has_dacl = 0;

            /* a label alone (no DACL) leaves the mode as it is made; the DACL comes from it (stored_sd_store) */
            sd_get_dacl( stored, &has_dacl );
            if (session0_server && has_dacl) sd = stored;
        }
        else if (get_error() == STATUS_BAD_INHERITANCE_ACL)
        {
            free( name );
            return NULL;
        }
    }

    if (sd || (options & FILE_DIRECTORY_FILE))
    {
        const struct sid *owner = sd ? sd_get_owner( sd ) : NULL;
        size_t end = strlen( name );
        char *slash = NULL, saved = 0;
        int dir_fd = root ? get_unix_fd( root ) : AT_FDCWD;
        struct stat st_dir;

        while (end > 1 && name[end - 1] == '/') end--;  /* "dir/" names dir, whose parent is wanted */
        while (end > 0 && name[end - 1] != '/') end--;
        if (end) slash = name + end - 1;

        if (!owner)
            owner = token_get_owner( current->process->token );
        /* a directory's read-only attribute goes into the xattr (ntdll); it stays writable, as on Windows */
        mode = sd ? sd_to_mode( sd, owner ) : 0777;

        /* B41: a new file or directory in a directory of the system group (the machine root) takes that
         * group; its ACEs for SYSTEM, the service accounts, Administrators and Everyone give the group bits, as
         * file_set_sd does for a DACL set later. Without them a folder that grants only SYSTEM and NetworkService
         * (Office's licensing folder) was made with mode 0 and could not even be opened by its creator. */
        if (dir_fd == -1) clear_error();  /* open_fd reports a bad root itself */
        else
        {
            /* ponytail: the parent is looked up apart from the create; one who can swap a component of the creator's
             * path in between controls where the file goes anyway (a create in place would need open_fd's help) */
            if (slash) { saved = slash[1]; slash[1] = 0; }
            /* (with the system group: the user may not search a folder that an elevated program locked) */
            if (sysrun_fstatat( dir_fd, slash ? name : ".", &st_dir, 0 )) memset( &st_dir, 0, sizeof(st_dir) );  /* open_fd reports it */
            /* the root of drive C: on Windows a folder made there inherits "Authenticated Users: modify" for itself and everything in it */
            if (!sd && sysrun_is_drive_c( &st_dir )) in_drive_c = 1;
            else if (!sd)
                /* BXSRV-25 (Q1), BWO-2: C:\ProgramData and the folders made there without a descriptor of their own. On
                 * Windows they inherit an entry that lets every user add files and folders, which only their maker or an
                 * administrator removes: a sticky folder that everybody may write, as setup makes ProgramData. A folder that
                 * a user's program makes stays as it is: in a sticky one an elevated program could not remove other
                 * users' files, since the folder is the user's. The setgid bit: sd_machine_folder_bits. */
                open_folder = sysrun_is_machine_folder( &st_dir ) &&
                              (st_dir.st_mode & (S_ISVTX | S_ISGID | S_IWOTH)) == (S_ISVTX | S_IWOTH);
            else if ((in_machine = sysrun_is_machine_folder( &st_dir )) || (st_dir.st_mode & S_ISGID))
            {
                mode = sd_system_group_mode( sd, st_dir.st_gid, mode );
                /* the creator is the Unix owner and, to create here at all, a member of the system group: when
                 * the DACL gives it nothing and denies nothing, it keeps the group's bits as its own (Linux checks
                 * only the owner bits for the owner, so the new folder could not be opened); an explicit deny
                 * stays */
                if (!(mode & S_IRWXU) && sysrun_machine_root() && st_dir.st_gid == sysrun_group() &&
                    !sd_has_deny( sd ))
                    mode |= (mode & S_IRWXG) << 3;
            }
            if (slash) slash[1] = saved;
        }
    }
    else
        mode = (attrs & FILE_ATTRIBUTE_READONLY) ? 0444 : 0666;

    if (is_file_executable( name ))
    {
        if (mode & S_IRUSR)
            mode |= S_IXUSR;
        if (mode & S_IRGRP)
            mode |= S_IXGRP;
        if (mode & S_IROTH)
            mode |= S_IXOTH;
    }

    access = map_access( access, &file_type.mapping );

    if ((open_folder || in_drive_c || (sd && sysrun_machine_root())) && disposition != FILE_OPEN && disposition != FILE_OVERWRITE)
    {
        struct stat st_old;
        int dir_fd = root ? get_unix_fd( root ) : AT_FDCWD;

        if (dir_fd == -1) clear_error();
        else is_new = sysrun_fstatat( dir_fd, name, &st_old, AT_SYMLINK_NOFOLLOW ) == -1 && errno == ENOENT;
    }
    wanted = mode;
    fd = open_fd( root, name, nt_name, &mode, access, sharing, disposition, options );
    if (!fd) goto done;
    if (is_new)
    {
        /* WineExplorer BXSRV-25: in the machine root the parent's default ACL limits a new entry's mode, so the write bit
         * that the descriptor gives every user would be lost. A user's program can do that only to what is its own. */
        struct stat st_new;
        int unix_fd = get_unix_fd( fd );

        if (unix_fd == -1 || fstat( unix_fd, &st_new )) clear_error();
        else if (open_folder)
        {
            if (sysrun_is_machine_folder( &st_new )) sysrun_fchmod( unix_fd, S_ISVTX | 0777 );
        }
        else if (in_drive_c)
        {
            /* (as sd_machine_folder_bits has it for a folder whose descriptor says so) */
            if (sysrun_is_machine_folder( &st_new ) && !sysrun_fchmod( unix_fd, S_ISGID | 0777 ))
            {
                set_inherited_users( unix_fd, S_IRWXO );
                mode = (st_new.st_mode & S_IFMT) | S_ISGID | 0777;
            }
        }
        else if (sysrun_owns_for_current( &st_new ) || (in_machine && st_new.st_uid == getuid()))
        {
            mode_t bits = st_new.st_mode & 07000;

            if (S_ISDIR( st_new.st_mode ) && sysrun_owns_for_current( &st_new )) bits = sd_machine_folder_bits( sd, wanted );
            if (((wanted & ~st_new.st_mode & 0777) || bits != (st_new.st_mode & 07000)) &&
                !sysrun_fchmod( unix_fd, bits | (wanted & 0777) ) && !fstat( unix_fd, &st_new )) mode = st_new.st_mode;
            sd_set_inherited_users( unix_fd, sd );
        }
    }
    if (stored) stored_sd_store( get_unix_fd( fd ), stored, NULL );  /* a failure is logged; the made one is read back */

    if (S_ISDIR(mode))
        obj = create_dir_obj( fd, access, mode );
    else if (S_ISCHR(mode) && is_serial_fd( fd ))
        obj = create_serial( fd );
    else
        obj = create_file_obj( fd, access, mode );

    release_object( fd );

done:
    free( stored );
    free( name );
    return obj;
}

static void file_dump( struct object *obj, int verbose )
{
    struct file *file = (struct file *)obj;
    assert( obj->ops == &file_ops );
    fprintf( stderr, "File fd=%p\n", file->fd );
}

static enum server_fd_type file_get_fd_type( struct fd *fd )
{
    struct file *file = get_fd_user( fd );

    if (S_ISREG(file->mode) || S_ISBLK(file->mode)) return FD_TYPE_FILE;
    if (S_ISDIR(file->mode)) return FD_TYPE_DIR;
    return FD_TYPE_CHAR;
}

static struct fd *file_get_fd( struct object *obj )
{
    struct file *file = (struct file *)obj;
    assert( obj->ops == &file_ops );
    return (struct fd *)grab_object( file->fd );
}

struct security_descriptor *mode_to_sd( mode_t mode, const struct sid *user, const struct sid *group )
{
    struct security_descriptor *sd;
    unsigned char flags;
    size_t dacl_size;
    struct ace *ace;
    struct acl *dacl;
    char *ptr;

    dacl_size = sizeof(*dacl) + sizeof(*ace) + sid_len( &local_system_sid );
    if (mode & S_IRWXU) dacl_size += sizeof(*ace) + sid_len( user );
    if ((!(mode & S_IRUSR) && (mode & (S_IRGRP|S_IROTH))) ||
        (!(mode & S_IWUSR) && (mode & (S_IWGRP|S_IWOTH))) ||
        (!(mode & S_IXUSR) && (mode & (S_IXGRP|S_IXOTH))))
        dacl_size += sizeof(*ace) + sid_len( user );
    if (mode & S_IRWXO) dacl_size += sizeof(*ace) + sid_len( &world_sid );

    sd = mem_alloc( sizeof(*sd) + sid_len( user ) + sid_len( group ) + dacl_size );
    if (!sd) return sd;

    sd->control = SE_DACL_PRESENT;
    sd->owner_len = sid_len( user );
    sd->group_len = sid_len( group );
    sd->sacl_len = 0;
    sd->dacl_len = dacl_size;

    ptr = mem_append( sd + 1, user, sd->owner_len );
    ptr = mem_append( ptr, group, sd->group_len );

    dacl = (struct acl *)ptr;
    dacl->revision = ACL_REVISION;
    dacl->pad1     = 0;
    dacl->size     = dacl_size;
    dacl->count    = 1;
    dacl->pad2     = 0;
    if (mode & S_IRWXU) dacl->count++;
    if ((!(mode & S_IRUSR) && (mode & (S_IRGRP|S_IROTH))) ||
        (!(mode & S_IWUSR) && (mode & (S_IWGRP|S_IWOTH))) ||
        (!(mode & S_IXUSR) && (mode & (S_IXGRP|S_IXOTH))))
        dacl->count++;
    if (mode & S_IRWXO) dacl->count++;

    flags = (mode & S_IFDIR) ? OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE : 0;

    /* always give FILE_ALL_ACCESS for Local System */
    ace = set_ace( (struct ace *)(dacl + 1), &local_system_sid,
                   ACCESS_ALLOWED_ACE_TYPE, flags, FILE_ALL_ACCESS );

    if (mode & S_IRWXU)
    {
        /* appropriate access rights for the user */
        ace = set_ace( ace_next( ace ), user, ACCESS_ALLOWED_ACE_TYPE, flags, DELETE | WRITE_DAC | WRITE_OWNER );
        if (mode & S_IRUSR) ace->mask |= FILE_GENERIC_READ | FILE_GENERIC_EXECUTE;
        if (mode & S_IWUSR) ace->mask |= FILE_GENERIC_WRITE | FILE_DELETE_CHILD;
    }
    if ((!(mode & S_IRUSR) && (mode & (S_IRGRP|S_IROTH))) ||
        (!(mode & S_IWUSR) && (mode & (S_IWGRP|S_IWOTH))) ||
        (!(mode & S_IXUSR) && (mode & (S_IXGRP|S_IXOTH))))
    {
        /* deny just in case the user is a member of the group */
        ace = set_ace( ace_next( ace ), user, ACCESS_DENIED_ACE_TYPE, flags, 0 );
        if (!(mode & S_IRUSR) && (mode & (S_IRGRP|S_IROTH)))
            ace->mask |= FILE_GENERIC_READ | FILE_GENERIC_EXECUTE;
        if (!(mode & S_IWUSR) && (mode & (S_IWGRP|S_IWOTH)))
            ace->mask |= FILE_GENERIC_WRITE | DELETE | FILE_DELETE_CHILD;
        ace->mask &= ~STANDARD_RIGHTS_ALL; /* never deny standard rights */
    }
    if (mode & S_IRWXO)
    {
        /* appropriate access rights for Everyone */
        ace = set_ace( ace_next( ace ), &world_sid, ACCESS_ALLOWED_ACE_TYPE, flags, 0 );
        if (mode & S_IROTH) ace->mask |= FILE_GENERIC_READ | FILE_GENERIC_EXECUTE;
        if (mode & S_IWOTH) ace->mask |= FILE_GENERIC_WRITE | DELETE | FILE_DELETE_CHILD;
    }

    return sd;
}

static struct security_descriptor *file_get_sd( struct object *obj )
{
    struct file *file = (struct file *)obj;
    const struct security_descriptor *stored;
    struct stat st;
    int unix_fd;
    struct security_descriptor *sd;
    int managed;

    assert( obj->ops == &file_ops );

    unix_fd = get_file_unix_fd( file );

    sd = e1s_profile_file_sd( unix_fd, &managed );
    if (managed) return sd;

    if (unix_fd == -1 || fstat( unix_fd, &st ) == -1)
        return obj->sd;

    /* WineExplorer stored descriptors: returned to the query (get_security_object); obj->sd stays the one made from the
     * mode, which is what check_object_access uses for everybody but a confined token (B369), which is judged against
     * what this returns */
    stored = stored_sd_get( unix_fd, &st );

    /* mode and uid the same? if so, no need to re-generate security descriptor */
    if (obj->sd && (st.st_mode & (S_IRWXU|S_IRWXO)) == (file->mode & (S_IRWXU|S_IRWXO)) &&
        (st.st_uid == file->uid))
        return stored ? (struct security_descriptor *)stored : obj->sd;

    sd = mode_to_sd( st.st_mode,
                     security_unix_uid_to_sid( st.st_uid ),
                     token_get_primary_group( current->process->token ));
    if (!sd) return stored ? (struct security_descriptor *)stored : obj->sd;

    file->mode = st.st_mode;
    file->uid = st.st_uid;
    free( obj->sd );
    obj->sd = sd;
    return stored ? (struct security_descriptor *)stored : sd;
}

static mode_t file_access_to_mode( unsigned int access )
{
    mode_t mode = 0;

    access = map_access( access, &file_type.mapping );
    if (access & FILE_READ_DATA)  mode |= 4;
    if (access & (FILE_WRITE_DATA|FILE_APPEND_DATA)) mode |= 2;
    if (access & FILE_EXECUTE)    mode |= 1;
    return mode;
}

mode_t sd_to_mode( const struct security_descriptor *sd, const struct sid *owner )
{
    mode_t new_mode = 0;
    mode_t bits_to_set = ~0;
    mode_t mode;
    int present;
    const struct acl *dacl = sd_get_dacl( sd, &present );

    if (present && dacl)
    {
        const struct ace *ace = (const struct ace *)(dacl + 1);
        unsigned int i;

        for (i = 0; i < dacl->count; i++, ace = ace_next( ace ))
        {
            const struct sid *sid = (const struct sid *)(ace + 1);

            if (ace->flags & INHERIT_ONLY_ACE) continue;

            mode = file_access_to_mode( ace->mask );
            switch (ace->type)
            {
                case ACCESS_DENIED_ACE_TYPE:
                    if (equal_sid( sid, &world_sid ))
                    {
                        bits_to_set &= ~((mode << 6) | (mode << 3) | mode); /* all */
                    }
                    else if (token_sid_present( current->process->token, owner, TRUE ) &&
                             token_sid_present( current->process->token, sid, TRUE ))
                    {
                        bits_to_set &= ~((mode << 6) | (mode << 3));  /* user + group */
                    }
                    else if (equal_sid( sid, owner ))
                    {
                        bits_to_set &= ~(mode << 6);  /* user only */
                    }
                    break;
                case ACCESS_ALLOWED_ACE_TYPE:
                    if (equal_sid( sid, &world_sid ))
                    {
                        mode = (mode << 6) | (mode << 3) | mode;  /* all */
                        new_mode |= mode & bits_to_set;
                        bits_to_set &= ~mode;
                    }
                    /* (with the SIDs of its AppContainer: this is about the mode of its own file, not about who is let in) */
                    else if (token_sid_present( current->process->token, owner, FALSE ) &&
                             token_sid_present( current->process->token, sid, FALSE ))
                    {
                        mode = (mode << 6) | (mode << 3);  /* user + group */
                        new_mode |= mode & bits_to_set;
                        bits_to_set &= ~mode;
                    }
                    else if (equal_sid( sid, owner ))
                    {
                        mode = (mode << 6);  /* user only */
                        new_mode |= mode & bits_to_set;
                        bits_to_set &= ~mode;
                    }
                    break;
            }
        }
    }
    else
        /* no ACL means full access rights to anyone */
        new_mode = S_IRWXU | S_IRWXG | S_IRWXO;

    return new_mode;
}

/* the groups that every user is in: in the machine root their ACEs give the others' bits */
static int is_users_sid( const struct sid *sid )
{
    static const struct sid authenticated_users = { SID_REVISION, 1, SECURITY_NT_AUTHORITY, { SECURITY_AUTHENTICATED_USER_RID } };
    static const struct sid interactive = { SID_REVISION, 1, SECURITY_NT_AUTHORITY, { SECURITY_INTERACTIVE_RID } };

    return equal_sid( sid, &builtin_users_sid ) || equal_sid( sid, &world_sid ) ||
           equal_sid( sid, &authenticated_users ) || equal_sid( sid, &interactive );
}

/* WineExplorer BXSRV-25: the sticky and setgid bits of a folder of admins_user's that has this descriptor; mode is what
 * sd_system_group_mode made of it. Linux' write bit on a folder also allows to remove and rename everything in it. On
 * Windows that takes FILE_DELETE_CHILD on the folder or DELETE on the entry, and an installer often lets Users only add
 * (ProgramData's own entry for them does): such a folder is sticky, so that nobody replaces another's file.
 * A sticky folder without the setgid bit says that folders made in it without a descriptor are open to Users too
 * (create_file); that is so when the entry is inherited by folders. */
mode_t sd_machine_folder_bits( const struct security_descriptor *sd, mode_t mode )
{
    const unsigned int add = FILE_ADD_FILE | FILE_ADD_SUBDIRECTORY;
    unsigned int i, access, folder = 0, folder_denied = 0, files = 0, files_denied = 0, folders = 0, folders_denied = 0;
    const struct acl *dacl;
    const struct ace *ace;
    int present;

    if (!(mode & S_IWOTH)) return S_ISGID;
    if (!(dacl = sd_get_dacl( sd, &present )) || !present) return S_ISGID;  /* no DACL: full access */
    for (i = 0, ace = ace_first( dacl ); i < dacl->count; i++, ace = ace_next( ace ))
    {
        if (!is_users_sid( (const struct sid *)(ace + 1) )) continue;
        access = map_access( ace->mask, &file_type.mapping );
        if (ace->type == ACCESS_DENIED_ACE_TYPE)
        {
            if (!(ace->flags & INHERIT_ONLY_ACE)) folder_denied |= access;
            if (ace->flags & OBJECT_INHERIT_ACE) files_denied |= access;
            if (ace->flags & CONTAINER_INHERIT_ACE) folders_denied |= access;
        }
        else if (ace->type == ACCESS_ALLOWED_ACE_TYPE)
        {
            if (!(ace->flags & INHERIT_ONLY_ACE)) folder |= access & ~folder_denied;
            if (ace->flags & OBJECT_INHERIT_ACE) files |= access & ~files_denied;
            if (ace->flags & CONTAINER_INHERIT_ACE) folders |= access & ~folders_denied;
        }
    }
    if ((folder & FILE_DELETE_CHILD) || (files & DELETE)) return S_ISGID;
    return S_ISVTX | ((folders & add) ? 0 : S_ISGID);
}

/* WineExplorer BXSRV-25: a folder of the machine root got a descriptor with ACEs for what is made in it later. Files and
 * folders made there by Unix rules take the folder's default ACL, whose entry for others is set to what those ACEs give
 * every user: with "Users: modify" a second user can change what the first one made. Without a default ACL, or without
 * inheritable ACEs, nothing changes. unix_fd is the folder's. */
void sd_set_inherited_users( int unix_fd, const struct security_descriptor *sd )
{
    mode_t bits, users = 0, denied = 0;
    int present, inheritable = 0;
    const struct acl *dacl;
    const struct ace *ace;
    unsigned int i;

    if (!(dacl = sd_get_dacl( sd, &present )) || !present) return;
    for (i = 0, ace = ace_first( dacl ); i < dacl->count; i++, ace = ace_next( ace ))
    {
        if (!(ace->flags & OBJECT_INHERIT_ACE)) continue;
        inheritable = 1;
        if (!is_users_sid( (const struct sid *)(ace + 1) )) continue;
        bits = file_access_to_mode( ace->mask );
        if (ace->type == ACCESS_DENIED_ACE_TYPE) denied |= bits;
        else if (ace->type == ACCESS_ALLOWED_ACE_TYPE) users |= bits & ~denied;
    }
    if (inheritable) set_inherited_users( unix_fd, users );
}

/* the rights of others (rwx) in the default ACL of a folder in the machine root */
static void set_inherited_users( int unix_fd, mode_t users )
{
#ifdef __linux__
    static const char name[] = "system.posix_acl_default";
    struct { unsigned int version; struct { unsigned short tag, perm; unsigned int id; } entry[64]; } posix;
    int raised, owner;
    struct stat st;
    unsigned int i;
    ssize_t size;

    if (!sysrun_machine_root() || fstat( unix_fd, &st ) || !S_ISDIR( st.st_mode )) return;
    if (st.st_gid != sysrun_group() && st.st_uid != getuid()) return;

    raised = sysrun_raise_for_fd( unix_fd );
    if ((size = fgetxattr( unix_fd, name, &posix, sizeof(posix) )) >= (ssize_t)sizeof(posix.version) && posix.version == 2)
    {
        /* a user's folder: only when its default ACL comes from the machine root */
        for (i = 0; st.st_gid != sysrun_group() && i < (size - sizeof(posix.version)) / sizeof(posix.entry[0]); i++)
            if (posix.entry[i].tag == 0x08 /* ACL_GROUP */ && posix.entry[i].id == sysrun_group()) st.st_gid = sysrun_group();
        for (i = 0; st.st_gid == sysrun_group() && i < (size - sizeof(posix.version)) / sizeof(posix.entry[0]); i++)
        {
            if (posix.entry[i].tag != 0x20 /* ACL_OTHER */ || posix.entry[i].perm == users) continue;
            posix.entry[i].perm = users;
            owner = st.st_uid != getuid() && sysrun_owner_raise( unix_fd, &st );
            if (fsetxattr( unix_fd, name, &posix, size, 0 ))
                fprintf( stderr, "wineserver: a folder's rights for new files were not set: %s\n", strerror( errno ));
            sysrun_owner_drop( owner );
        }
    }
    sysrun_drop( raised );
#endif
}

/* WineExplorer system tier (B41): on a file of the machine root whose group is the system group, that group stands
 * for SYSTEM, the service accounts and Administrators (an elevated program), none of which has a Unix account of its
 * own. Their ACEs give the group bits, which sd_to_mode would derive from the owner instead; the owner keeps the user
 * bits. Users, Authenticated Users, Interactive and Everyone give the others' bits (BXSRV-25): sd_to_mode gives those of
 * the first three to the owner and the group, so that a grant to Users reached only the user who installed the program.
 * Without the system role, or for any other group, the mode is as sd_to_mode makes it. */
mode_t sd_system_group_mode( const struct security_descriptor *sd, gid_t gid, mode_t mode )
{
    static const struct sid local_service = { SID_REVISION, 1, SECURITY_NT_AUTHORITY, { SECURITY_LOCAL_SERVICE_RID } };
    static const struct sid network_service = { SID_REVISION, 1, SECURITY_NT_AUTHORITY, { SECURITY_NETWORK_SERVICE_RID } };
    mode_t group = 0, denied = 0, other = 0, other_denied = 0, bits;
    const struct acl *dacl;
    const struct ace *ace;
    unsigned int i;
    int present;

    if (!sysrun_machine_root() || gid != sysrun_group()) return mode;
    if (!(dacl = sd_get_dacl( sd, &present )) || !present) return mode | S_IRWXG;  /* no DACL: full access */
    for (i = 0, ace = ace_first( dacl ); i < dacl->count; i++, ace = ace_next( ace ))
    {
        const struct sid *sid = (const struct sid *)(ace + 1);

        if (ace->flags & INHERIT_ONLY_ACE) continue;
        if (is_users_sid( sid ))
        {
            bits = file_access_to_mode( ace->mask );
            if (ace->type == ACCESS_DENIED_ACE_TYPE) other_denied |= bits;
            else if (ace->type == ACCESS_ALLOWED_ACE_TYPE) other |= bits & ~other_denied;
        }
        if (!equal_sid( sid, &local_system_sid ) && !equal_sid( sid, &builtin_admins_sid ) &&
            !equal_sid( sid, &local_service ) && !equal_sid( sid, &network_service ) && !equal_sid( sid, &world_sid ))
            continue;
        bits = file_access_to_mode( ace->mask ) << 3;
        if (ace->type == ACCESS_DENIED_ACE_TYPE) denied |= bits;
        else if (ace->type == ACCESS_ALLOWED_ACE_TYPE) group |= bits & ~denied;
    }
    return (mode & ~(S_IRWXG | S_IRWXO)) | group | other;
}

static int file_set_sd( struct object *obj, const struct security_descriptor *sd,
                        unsigned int set_info )
{
    struct file *file = (struct file *)obj;
    struct security_descriptor *before;
    struct stat st;
    mode_t final;
    unsigned int status;
    int unix_fd, ret;
    int managed;

    assert( obj->ops == &file_ops );

    unix_fd = get_file_unix_fd( file );
    e1s_profile_file_sd( unix_fd, &managed );
    if (managed) { set_error( STATUS_ACCESS_DENIED ); return 0; }

    if (unix_fd == -1 || fstat( unix_fd, &st ) == -1) return 1;
    /* step 3: a label above the caller's own level is refused (ERROR_INVALID_LABEL, as on Windows) */
    if ((status = stored_sd_check_label_set( sd, set_info )))
    {
        set_error( status );
        return 0;
    }

    /* WineExplorer stored descriptors (session 0): the read-back before the change, merged with it afterwards */
    before = stored_sd_before_set( unix_fd, &st, obj->sd );
    final = st.st_mode;
    if (!file_set_sd_mode( obj, sd, set_info, unix_fd, &st, &final ))
    {
        free( before );
        return 0;
    }
    if (!(ret = stored_sd_after_set( unix_fd, before, sd, set_info, final ))) file_set_error();
    free( before );
    return ret;
}

/* *final is the mode the file must end with: the owner's write bit may still be there (stored_sd_first_mode) */
static int file_set_sd_mode( struct object *obj, const struct security_descriptor *sd, unsigned int set_info,
                             int unix_fd, const struct stat *pst, mode_t *final )
{
    const struct sid *owner;
    struct stat st = *pst;
    mode_t mode;

    if (set_info & OWNER_SECURITY_INFORMATION)
    {
        owner = sd_get_owner( sd );
        if (!owner)
        {
            set_error( STATUS_INVALID_SECURITY_DESCR );
            return 0;
        }
        if (!obj->sd || !equal_sid( owner, sd_get_owner( obj->sd ) ))
        {
            /* FIXME: get Unix uid and call fchown */
        }
    }
    else if (obj->sd)
        owner = sd_get_owner( obj->sd );
    else
        owner = token_get_owner( current->process->token );

    /* group and sacl not supported */

    if (set_info & DACL_SECURITY_INFORMATION)
    {
        /* keep the bits that we don't map to access rights in the ACL */
        mode = st.st_mode & (S_ISUID|S_ISGID|S_ISVTX);
        mode |= sd_to_mode( sd, owner );
        mode = sd_system_group_mode( sd, st.st_gid, mode );
        *final = mode;
        mode = stored_sd_first_mode( &st, mode );

        if (((st.st_mode ^ mode) & (S_IRWXU|S_IRWXG|S_IRWXO)) && sysrun_fchmod( unix_fd, mode ) == -1)
        {
            file_set_error();
            return 0;
        }
    }
    return 1;
}

/* times and attributes of a file or folder that belongs to admins_user (BXSRV-25). The caller must be of the system role
 * (sysrun_owns_for_current) and the file opened with the system group (BXSRV-37), and that is the check: a handle's FILE_WRITE_ATTRIBUTES proves nothing, since such an open is
 * read-only for Linux and any program that can read the file gets it, and kernelbase's SetFileAttributes opens without
 * it. The caller names attributes, never mode bits. */
DECL_HANDLER(set_owned_file_info)
{
#ifdef __linux__
    static const char name[] = "user.DOSATTRIB";
    const timeout_t unix_epoch = (timeout_t)(369 * 365 + 89) * 86400 * 10000000;
    struct timespec times[2] = { { 0, UTIME_OMIT }, { 0, UTIME_OMIT } };
    unsigned int stored = req->attributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM);
    int unix_fd, raised, owner, len, ok;
    struct object *obj;
    struct fd *fd;
    struct stat st;
    char data[16];
    mode_t mode, cur;

    if (!(obj = get_handle_obj( current->process, req->handle, 0, NULL ))) return;
    fd = get_obj_fd( obj );
    release_object( obj );
    if (!fd) return;
    if ((unix_fd = get_unix_fd( fd )) == -1 || fstat( unix_fd, &st ) ||
        (!S_ISREG( st.st_mode ) && !S_ISDIR( st.st_mode )) || !sysrun_owns_for_current( &st ))
    {
        set_error( STATUS_ACCESS_DENIED );
        release_object( fd );
        return;
    }
    if (req->atime)
    {
        times[0].tv_sec = (req->atime - unix_epoch) / 10000000;
        times[0].tv_nsec = (req->atime % 10000000) * 100;
    }
    if (req->mtime)
    {
        times[1].tv_sec = (req->mtime - unix_epoch) / 10000000;
        times[1].tv_nsec = (req->mtime % 10000000) * 100;
    }
    /* as ntdll's fd_set_file_info; the system group, whose members elevated programs are, gets the write bit back too */
    mode = cur = st.st_mode & 07777;
    if (req->attributes)
    {
        mode &= ~S_ISUID;
        if (S_ISDIR( st.st_mode )) stored |= req->attributes & FILE_ATTRIBUTE_READONLY;
        else mode &= ~S_ISGID;
        if (!S_ISDIR( st.st_mode ) && (req->attributes & FILE_ATTRIBUTE_READONLY)) mode &= ~0222;
        else mode |= 0600 | ((mode & 040) >> 1);
    }

    raised = sysrun_raise_for_fd( unix_fd );
    if ((owner = sysrun_owner_raise( unix_fd, &st )))
    {
        /* the attribute first, and with the write bit, also for a file that is and stays read-only: without it nobody may set it */
        len = snprintf( data, sizeof(data), "0x%x", stored );
        ok = 1;
        if (req->attributes && !(cur & 0200) && (ok = !fchmod( unix_fd, cur | 0200 ))) cur |= 0200;
        if (ok && req->attributes &&
            ((stored || req->force_xattr || st.st_nlink > 1) ? fsetxattr( unix_fd, name, data, len, 0 )
                                                                    : fremovexattr( unix_fd, name )) &&
            errno != ENODATA && errno != ENOTSUP)
            ok = 0;
        if (ok && mode != cur) ok = !fchmod( unix_fd, mode );
        if (ok && (req->atime || req->mtime)) ok = !futimens( unix_fd, times );
        if (!ok)
        {
            file_set_error();
            if (cur != (st.st_mode & 07777)) fchmod( unix_fd, st.st_mode & 07777 );
        }
        sysrun_owner_drop( owner );
    }
    else set_error( STATUS_ACCESS_DENIED );
    sysrun_drop( raised );
    release_object( fd );
#else
    set_error( STATUS_ACCESS_DENIED );
#endif
}

/* fchmod for a DACL change: an elevated caller's change runs with the system group, so that the kernel keeps the
 * setgid bit of a machine-root directory (it clears it for a caller outside the file's group) */
int sysrun_fchmod( int fd, mode_t mode )
{
    char name[32];
    const char *path = path_fd_name( fd, name );
    struct stat st = { 0 };
    int raised = sysrun_raise_for_fd( fd ), owner = raised && !fstat( fd, &st ) && sysrun_owner_raise( fd, &st ), ret;

    if (raised) mode &= ~(S_ISUID | (S_ISDIR( st.st_mode ) ? 0 : S_ISGID));  /* no program ever makes such a file here */
    ret = path ? chmod( path, mode ) : fchmod( fd, mode );
    sysrun_owner_drop( owner );
    if (ret == -1 && path && errno == ENOENT) errno = EACCES;  /* no /proc: never the file's own name instead */
    sysrun_drop( raised );
    return ret;
}

/* WineExplorer B300: the calls that change or read a file through its descriptor do not take an O_PATH one; the same
 * calls by this path reach the opened inode. NULL for any other descriptor */
const char *path_fd_name( int fd, char name[32] )
{
#if defined(O_PATH) && defined(__linux__)
    int flags = fcntl( fd, F_GETFL );

    if (flags != -1 && (flags & O_PATH))
    {
        snprintf( name, 32, "/proc/self/fd/%d", fd );
        return name;
    }
#endif
    return NULL;
}

/* WineExplorer B300 (docs/OWNER_RIGHTS_FILES.md): which of READ_CONTROL and WRITE_DAC the current thread gets on a file
 * of this server's account that the Unix mode does not let it open, by Windows' rules (owner rights, OWNER RIGHTS ACEs).
 * The only place where a stored descriptor (session 0) takes part in a decision. No error is set */
unsigned int file_owner_rights( int unix_fd, struct stat *st )
{
    static const struct object_ops ops = { .type = &file_type, .map_access = default_map_access };
    struct token *token = current->token ? current->token : current->process->token;
    unsigned int access = MAXIMUM_ALLOWED, rights = token_implicit_owner_rights( token );
    const struct security_descriptor *stored;
    struct security_descriptor *made = NULL;
    struct object obj = { .ops = &ops };

    if (!rights) return 0;
    if (!(stored = stored_sd_get( unix_fd, st )))
        made = mode_to_sd( st->st_mode, security_unix_uid_to_sid( st->st_uid ),
                           token_get_primary_group( current->process->token ));
    obj.sd = stored ? (struct security_descriptor *)stored : made;
    if (!obj.sd || !check_object_access( NULL, &obj, &access )) rights = 0;
    clear_error();
    free( made );
    return rights & access;
}

int is_file_object( struct object *obj )
{
    return obj->ops == &file_ops;
}

/* the rights a file opened for its owner's rights only is limited to; 0 for any other object */
unsigned int file_owner_limit( struct object *obj )
{
    return obj->ops == &file_ops && ((struct file *)obj)->fd ? fd_owner_limit( ((struct file *)obj)->fd ) : 0;
}

static struct object *file_lookup_name( struct object *obj, struct unicode_str *name,
                                        unsigned int attr, struct object *root )
{
    if (!name || !name->len) return NULL;  /* open the file itself */

    set_error( STATUS_OBJECT_PATH_NOT_FOUND );
    return NULL;
}

static struct object *file_open_file( struct object *obj, unsigned int access,
                                      unsigned int sharing, unsigned int options )
{
    struct file *file = (struct file *)obj;
    struct object *new_file = NULL;
    char *unix_name;

    assert( obj->ops == &file_ops );

    if ((unix_name = dup_fd_name( file->fd, "" )))
    {
        new_file = create_file( NULL, unix_name, strlen(unix_name), get_nt_name(file->fd), access,
                                sharing, FILE_OPEN, options, 0, NULL );
        free( unix_name );
    }
    else set_error( STATUS_OBJECT_TYPE_MISMATCH );
    return new_file;
}

static struct list *file_get_kernel_obj_list( struct object *obj )
{
    struct file *file = (struct file *)obj;
    return &file->kernel_object;
}

static void file_destroy( struct object *obj )
{
    struct file *file = (struct file *)obj;
    assert( obj->ops == &file_ops );

    if (file->fd) release_object( file->fd );
}

/* set the last error depending on errno */
void file_set_error(void)
{
    switch (errno)
    {
    case ETXTBSY:
    case EAGAIN:    set_error( STATUS_SHARING_VIOLATION ); break;
    case EBADF:     set_error( STATUS_INVALID_HANDLE ); break;
    case ENOSPC:    set_error( STATUS_DISK_FULL ); break;
    case EACCES:
    case ESRCH:
    case EROFS:
    case EPERM:     set_error( STATUS_ACCESS_DENIED ); break;
    case EBUSY:     set_error( STATUS_FILE_LOCK_CONFLICT ); break;
    case ENOENT:    set_error( STATUS_NO_SUCH_FILE ); break;
    case EISDIR:    set_error( STATUS_FILE_IS_A_DIRECTORY ); break;
    case ENFILE:
    case EMFILE:    set_error( STATUS_TOO_MANY_OPENED_FILES ); break;
    case EEXIST:    set_error( STATUS_OBJECT_NAME_COLLISION ); break;
    case EINVAL:    set_error( STATUS_INVALID_PARAMETER ); break;
    case ESPIPE:    set_error( STATUS_ILLEGAL_FUNCTION ); break;
    case ENOTEMPTY: set_error( STATUS_DIRECTORY_NOT_EMPTY ); break;
    case EIO:       set_error( STATUS_ACCESS_VIOLATION ); break;
    case ENOTDIR:   set_error( STATUS_NOT_A_DIRECTORY ); break;
    case EFBIG:     set_error( STATUS_SECTION_TOO_BIG ); break;
    case ENODEV:    set_error( STATUS_NO_SUCH_DEVICE ); break;
    case ENXIO:     set_error( STATUS_NO_SUCH_DEVICE ); break;
    case EXDEV:     set_error( STATUS_NOT_SAME_DEVICE ); break;
    case ELOOP:     set_error( STATUS_REPARSE_POINT_NOT_RESOLVED ); break;
#ifdef EOVERFLOW
    case EOVERFLOW: set_error( STATUS_INVALID_PARAMETER ); break;
#endif
    default:
        perror("wineserver: file_set_error() can't map error");
        set_error( STATUS_UNSUCCESSFUL );
        break;
    }
}

struct file *get_file_obj( struct process *process, obj_handle_t handle, unsigned int access )
{
    return (struct file *)get_handle_obj( process, handle, access, &file_ops );
}

int get_file_unix_fd( struct file *file )
{
    return get_unix_fd( file->fd );
}

/* create a file */
DECL_HANDLER(create_file)
{
    struct object *file;
    struct fd *root_fd = NULL;
    struct object_params params;
    const char *name;
    data_size_t name_len;

    if (!get_req_object_attributes( &params )) return;
    if (params.root) release_object( params.root );

    if (req->create < 0 || req->create > FILE_MAXIMUM_DISPOSITION)
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }

    if (params.objattr->rootdir)
    {
        struct dir *root;

        if (!(root = get_dir_obj( current->process, params.objattr->rootdir, 0 ))) return;
        root_fd = get_obj_fd( (struct object *)root );
        release_object( root );
        if (!root_fd) return;
    }

    name = get_req_data_after_objattr( &params, &name_len );

    reply->handle = 0;
    if ((file = create_file( root_fd, name, name_len, params.name, req->access, req->sharing,
                             req->create, req->options, req->attrs, params.sd )))
    {
        struct fd *fd = current_is_confined() ? file->ops->get_fd( file ) : NULL;
        unsigned int granted = fd ? fd_confined_access( fd ) : 0;

        /* B369: for a confined token open_fd made the decision, against the object's descriptor and with what its folder
         * adds (DELETE, FILE_READ_ATTRIBUTES), or all that was asked for on an entry this request made, as on Windows.
         * Duplicates and later opens are judged by check_object_access */
        if (granted)
            reply->handle = alloc_handle_no_access_check( current->process, file,
                                                          map_obj_access( file, granted & ~MAXIMUM_ALLOWED ),
                                                          params.attr );
        else
        {
            clear_error();  /* get_fd of an object without one */
            reply->handle = alloc_handle( current->process, file, req->access, params.attr );
        }
        if (fd) release_object( fd );
        release_object( file );
    }
    if (root_fd) release_object( root_fd );
}

/* allocate a file handle for a Unix fd */
DECL_HANDLER(alloc_file_handle)
{
    struct file *file;
    int fd;

    reply->handle = 0;
    if ((fd = thread_get_inflight_fd( current, req->fd )) == -1)
    {
        set_error( STATUS_INVALID_HANDLE );
        return;
    }
    if ((file = create_file_for_fd( fd, req->access, FILE_SHARE_READ | FILE_SHARE_WRITE )))
    {
        reply->handle = alloc_handle( current->process, file, req->access, req->attributes );
        release_object( file );
    }
}

/* lock a region of a file */
DECL_HANDLER(lock_file)
{
    struct file *file;

    if ((file = get_file_obj( current->process, req->handle, 0 )))
    {
        if (fd_owner_limit( file->fd )) set_error( STATUS_ACCESS_DENIED );  /* B300 */
        else
        {
            reply->handle = lock_fd( file->fd, req->offset, req->count, req->shared, req->wait );
            reply->overlapped = is_fd_overlapped( file->fd );
        }
        release_object( file );
    }
}

/* unlock a region of a file */
DECL_HANDLER(unlock_file)
{
    struct file *file;

    if ((file = get_file_obj( current->process, req->handle, 0 )))
    {
        if (fd_owner_limit( file->fd )) set_error( STATUS_ACCESS_DENIED );  /* B300 */
        else
            unlock_fd( file->fd, req->offset, req->count );
        release_object( file );
    }
}
