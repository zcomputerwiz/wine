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
    mode_t mode;
    int stored_root;

    if (!len || ((nameptr[0] == '/') ^ !root) || (nt_name.len && ((nt_name.str[0] == '\\') ^ !root)))
    {
        set_error( STATUS_OBJECT_PATH_SYNTAX_BAD );
        return NULL;
    }
    if (!(name = mem_alloc( len + 1 ))) return NULL;
    memcpy( name, nameptr, len );
    name[len] = 0;

    /* WineExplorer stored descriptors (session 0 only): the supplied descriptor, or what a new entry inherits from a
     * parent with a stored one, is kept for read-back; the new entry's mode is made from it as from a supplied one */
    stored_root = root ? get_unix_fd( root ) : AT_FDCWD;
    if (stored_root == -1) clear_error();  /* open_fd reports a bad root itself */
    else if (stored_sd_create_wanted( stored_root, name, disposition, sd != NULL ))
    {
        if ((stored = stored_sd_for_create( stored_root, name, !!(options & FILE_DIRECTORY_FILE), sd ))) sd = stored;
        else if (get_error() == STATUS_BAD_INHERITANCE_ACL)
        {
            free( name );
            return NULL;
        }
    }

    if (sd)
    {
        const struct sid *owner = sd_get_owner( sd );
        size_t end = strlen( name );
        char *slash = NULL, saved = 0;
        int dir_fd = root ? get_unix_fd( root ) : AT_FDCWD;
        struct stat st_dir;

        while (end > 1 && name[end - 1] == '/') end--;  /* "dir/" names dir, whose parent is wanted */
        while (end > 0 && name[end - 1] != '/') end--;
        if (end) slash = name + end - 1;

        if (!owner)
            owner = token_get_owner( current->process->token );
        mode = sd_to_mode( sd, owner );

        /* B41: a new file or directory in a setgid directory of the system group (the machine root) takes that
         * group; its ACEs for SYSTEM, the service accounts, Administrators and Everyone give the group bits, as
         * file_set_sd does for a DACL set later. Without them a folder that grants only SYSTEM and NetworkService
         * (Office's licensing folder) was made with mode 0 and could not even be opened by its creator. */
        if (dir_fd == -1) clear_error();  /* open_fd reports a bad root itself */
        else
        {
            /* ponytail: the parent is looked up apart from the create; one who can swap a component of the creator's
             * path in between controls where the file goes anyway (a create in place would need open_fd's help) */
            if (slash) { saved = slash[1]; slash[1] = 0; }
            if (!fstatat( dir_fd, slash ? name : ".", &st_dir, 0 ) && (st_dir.st_mode & S_ISGID))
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
    else if (options & FILE_DIRECTORY_FILE)
        mode = 0777;  /* a directory's read-only attribute goes into the xattr (ntdll); it stays writable, as on Windows */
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

    fd = open_fd( root, name, nt_name, &mode, access, sharing, disposition, options );
    if (!fd) goto done;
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

    /* WineExplorer stored descriptors: returned to the query (get_security_object) only; obj->sd stays the one made
     * from the mode, which is what check_object_access uses */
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

/* WineExplorer system tier (B41): on a file of the machine root whose group is the system group, that group stands
 * for SYSTEM, the service accounts and Administrators (an elevated program), none of which has a Unix account of its
 * own. Their ACEs give the group bits, which sd_to_mode would derive from the owner instead; the owner and Everyone
 * keep the user and other bits. Without the system role, or for any other group, the mode is as sd_to_mode makes it. */
mode_t sd_system_group_mode( const struct security_descriptor *sd, gid_t gid, mode_t mode )
{
    static const struct sid local_service = { SID_REVISION, 1, SECURITY_NT_AUTHORITY, { SECURITY_LOCAL_SERVICE_RID } };
    static const struct sid network_service = { SID_REVISION, 1, SECURITY_NT_AUTHORITY, { SECURITY_NETWORK_SERVICE_RID } };
    mode_t group = 0, denied = 0, bits;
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
        if (!equal_sid( sid, &local_system_sid ) && !equal_sid( sid, &builtin_admins_sid ) &&
            !equal_sid( sid, &local_service ) && !equal_sid( sid, &network_service ) && !equal_sid( sid, &world_sid ))
            continue;
        bits = file_access_to_mode( ace->mask ) << 3;
        if (ace->type == ACCESS_DENIED_ACE_TYPE) denied |= bits;
        else if (ace->type == ACCESS_ALLOWED_ACE_TYPE) group |= bits & ~denied;
    }
    return (mode & ~S_IRWXG) | group;
}

static int file_set_sd( struct object *obj, const struct security_descriptor *sd,
                        unsigned int set_info )
{
    struct file *file = (struct file *)obj;
    struct security_descriptor *before;
    struct stat st;
    mode_t final;
    int unix_fd, ret;
    int managed;

    assert( obj->ops == &file_ops );

    unix_fd = get_file_unix_fd( file );
    e1s_profile_file_sd( unix_fd, &managed );
    if (managed) { set_error( STATUS_ACCESS_DENIED ); return 0; }

    if (unix_fd == -1 || fstat( unix_fd, &st ) == -1) return 1;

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

/* fchmod for a DACL change: an elevated caller's change runs with the system group, so that the kernel keeps the
 * setgid bit of a machine-root directory (it clears it for a caller outside the file's group) */
int sysrun_fchmod( int fd, mode_t mode )
{
    char name[32];
    const char *path = path_fd_name( fd, name );
    int raised = sysrun_raise_for_current(), ret = path ? chmod( path, mode ) : fchmod( fd, mode );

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
        reply->handle = alloc_handle( current->process, file, req->access, params.attr );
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
