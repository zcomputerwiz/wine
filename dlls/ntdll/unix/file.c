/*
 * NTDLL directory and file functions
 *
 * Copyright 1993 Erik Bos
 * Copyright 2003 Eric Pouech
 * Copyright 1996, 2004 Alexandre Julliard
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

#if 0
#pragma makedep unix
#endif

#include "config.h"

#include <assert.h>
#include <sys/types.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdio.h>
#include <limits.h>
#include <unistd.h>
#ifdef HAVE_MNTENT_H
#include <mntent.h>
#endif
#include <poll.h>
#include <sys/stat.h>
#ifdef HAVE_SYS_INOTIFY_H
# include <sys/inotify.h>
#endif
#ifdef HAVE_SYS_STATVFS_H
# include <sys/statvfs.h>
#endif
#ifdef HAVE_SYS_SYSCALL_H
# include <sys/syscall.h>
#endif
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/ioctl.h>
#ifdef HAVE_SYS_ATTR_H
#include <sys/attr.h>
#endif
#ifdef MAJOR_IN_MKDEV
# include <sys/mkdev.h>
#elif defined(MAJOR_IN_SYSMACROS)
# include <sys/sysmacros.h>
#endif
#ifdef HAVE_SYS_VNODE_H
/* Work around a conflict with Solaris' system list defined in sys/list.h. */
#define list SYSLIST
#define list_next SYSLIST_NEXT
#define list_prev SYSLIST_PREV
#define list_head SYSLIST_HEAD
#define list_tail SYSLIST_TAIL
#define list_move_tail SYSLIST_MOVE_TAIL
#define list_remove SYSLIST_REMOVE
#include <sys/vnode.h>
#undef list
#undef list_next
#undef list_prev
#undef list_head
#undef list_tail
#undef list_move_tail
#undef list_remove
#endif
#ifdef HAVE_LINUX_IOCTL_H
#include <linux/ioctl.h>
#endif
#ifdef HAVE_LINUX_MAJOR_H
# include <linux/major.h>
#endif
#ifdef HAVE_SYS_PARAM_H
#include <sys/param.h>
#endif
#ifdef HAVE_SYS_CONF_H
#include <sys/conf.h>
#endif
#ifdef HAVE_SYS_MOUNT_H
#include <sys/mount.h>
#endif
#ifdef HAVE_SYS_STATFS_H
#include <sys/statfs.h>
#endif
#ifdef HAVE_SYS_XATTR_H
#include <sys/xattr.h>
#endif
#ifdef HAVE_SYS_EXTATTR_H
#undef XATTR_ADDITIONAL_OPTIONS
#include <sys/extattr.h>
#endif
#ifdef __APPLE__
#include <CoreFoundation/CoreFoundation.h>
#endif
#include <time.h>
#include <unistd.h>

#include "ntstatus.h"
#include "windef.h"
#include "winnt.h"
#include "winioctl.h"
#include "winternl.h"
#include "ddk/ntddk.h"
#include "ntddscsi.h"
#include "ddk/ntddser.h"
#include "ddk/ntifs.h"
#include "ddk/wdm.h"
#define WINE_MOUNTMGR_EXTENSIONS
#include "ddk/mountmgr.h"
#include "wine/server.h"
#include "wine/list.h"
#include "wine/debug.h"
#include "unix_private.h"

WINE_DEFAULT_DEBUG_CHANNEL(file);
WINE_DECLARE_DEBUG_CHANNEL(winediag);

#define MAX_DOS_DRIVES 26

/* just in case... */
#undef VFAT_IOCTL_READDIR_BOTH
#undef EXT2_IOC_GETFLAGS
#undef EXT4_CASEFOLD_FL

#ifdef linux

/* We want the real kernel dirent structure, not the libc one */
typedef struct
{
    long d_ino;
    long d_off;
    unsigned short d_reclen;
    char d_name[256];
} KERNEL_DIRENT;

/* Define the VFAT ioctl to get both short and long file names */
#define VFAT_IOCTL_READDIR_BOTH  _IOR('r', 1, KERNEL_DIRENT [2] )

/* Define the ext2 ioctl for handling extra attributes */
#define EXT2_IOC_GETFLAGS _IOR('f', 1, long)

/* Case-insensitivity attribute */
#define EXT4_CASEFOLD_FL 0x40000000

#ifndef O_DIRECTORY
# define O_DIRECTORY 0200000 /* must be directory */
#endif

#ifndef AT_NO_AUTOMOUNT
#define AT_NO_AUTOMOUNT 0x800
#endif

#endif  /* linux */

#define IS_SEPARATOR(ch)   ((ch) == '\\' || (ch) == '/')

#define INVALID_NT_CHARS   '*','?','<','>','|','"'
#define INVALID_DOS_CHARS  INVALID_NT_CHARS,'+','=',',',';','[',']',' ','\345'

#define MAX_DIR_ENTRY_LEN 255  /* max length of a directory entry in chars */

#define MAX_IGNORED_FILES 4

#ifndef XATTR_USER_PREFIX
# define XATTR_USER_PREFIX "user."
#endif
#ifndef XATTR_USER_PREFIX_LEN
# define XATTR_USER_PREFIX_LEN (sizeof(XATTR_USER_PREFIX) - 1)
#endif

#define SAMBA_XATTR_DOS_ATTRIB  XATTR_USER_PREFIX "DOSATTRIB"
#define XATTR_ATTRIBS_MASK      (FILE_ATTRIBUTE_HIDDEN|FILE_ATTRIBUTE_SYSTEM)
/* a directory's read-only attribute is only a marker for the shell (Windows still creates files in it), so it is
 * kept in the xattr, never as Unix mode bits */
#define XATTR_DIR_ATTRIBS_MASK  (XATTR_ATTRIBS_MASK|FILE_ATTRIBUTE_READONLY)

#define XATTR_REPARSE XATTR_USER_PREFIX "WINEREPARSE"

struct file_identity
{
    dev_t dev;
    ino_t ino;
};

static struct file_identity ignored_files[MAX_IGNORED_FILES];
static unsigned int ignored_files_count;

union file_directory_info
{
    ULONG                              next;
    FILE_DIRECTORY_INFORMATION         dir;
    FILE_BOTH_DIRECTORY_INFORMATION    both;
    FILE_FULL_DIRECTORY_INFORMATION    full;
    FILE_ID_BOTH_DIRECTORY_INFORMATION id_both;
    FILE_ID_EXTD_BOTH_DIRECTORY_INFORMATION extd_both;
    FILE_ID_FULL_DIRECTORY_INFORMATION id_full;
    FILE_ID_GLOBAL_TX_DIR_INFORMATION  id_tx;
    FILE_NAMES_INFORMATION             names;
};

struct dir_data_buffer
{
    struct dir_data_buffer *next;    /* next buffer in the list */
    unsigned int            size;    /* total size of the buffer */
    unsigned int            pos;     /* current position in the buffer */
    char                    data[1];
};

struct dir_data_names
{
    const WCHAR *long_name;          /* long file name in Unicode */
    const WCHAR *short_name;         /* short file name in Unicode */
    const char  *unix_name;          /* Unix file name in host encoding */
};

struct dir_data
{
    unsigned int            size;    /* size of the names array */
    unsigned int            count;   /* count of used entries in the names array */
    unsigned int            pos;     /* current reading position in the names array */
    struct file_identity    id;      /* directory file identity */
    struct dir_data_names  *names;   /* directory file names */
    struct dir_data_buffer *buffer;  /* head of data buffers list */
    UNICODE_STRING          mask;    /* the mask used when creating the cache entry */
};

/* Keep a scan alive independently of the server slot, which can be recycled
 * as soon as the last Windows handle is closed. */
struct dir_cache_entry
{
    pthread_mutex_t mutex;          /* serializes the mask, contents and cursor */
    LONG            refs;           /* cache slot plus in-flight queries */
    struct dir_data *data;
};

static const unsigned int dir_data_buffer_initial_size = 4096;
static const unsigned int dir_data_cache_initial_size  = 256;
static const unsigned int dir_data_names_initial_size  = 64;

/* Protected by fd_cache_mutex, like the handle-to-fd lookup. */
static struct dir_cache_entry **dir_data_cache;
static unsigned int dir_data_cache_size;

static BOOL show_dot_files;
static mode_t start_umask;

static const WCHAR nt_prefixW[] = {'\\','?','?','\\'};
static const WCHAR dos_prefixW[] = {'\\','?','?','\\','A',':','\\'};
static const WCHAR unc_prefixW[] = {'\\','?','?','\\','U','N','C','\\'};
static const WCHAR unix_prefixW[] = {'\\','?','?','\\','u','n','i','x'};

/* at some point we may want to allow Winelib apps to set this */
static const BOOL is_case_sensitive = FALSE;

#ifndef __linux__
/* Only platforms using cwd-relative directory queries still need this lock. */
static pthread_mutex_t dir_mutex = PTHREAD_MUTEX_INITIALIZER;
#endif

/* check if a given Unicode char is OK in a DOS short name */
static inline BOOL is_invalid_dos_char( WCHAR ch )
{
    static const WCHAR invalid_chars[] = { INVALID_DOS_CHARS,'~','.',0 };
    if (ch > 0x7f) return TRUE;
    return wcschr( invalid_chars, ch ) != NULL;
}

static inline void ignore_file( const char *name )
{
    struct stat st;
    assert( ignored_files_count < MAX_IGNORED_FILES );
    if (!stat( name, &st ))
    {
        ignored_files[ignored_files_count].dev = st.st_dev;
        ignored_files[ignored_files_count].ino = st.st_ino;
        ignored_files_count++;
    }
}

static inline BOOL is_same_file( const struct file_identity *file, const struct stat *st )
{
    return st->st_dev == file->dev && st->st_ino == file->ino;
}

static inline BOOL is_ignored_file( const struct stat *st )
{
    unsigned int i;

    for (i = 0; i < ignored_files_count; i++)
        if (is_same_file( &ignored_files[i], st )) return TRUE;
    return FALSE;
}

static inline unsigned int dir_info_align( unsigned int len )
{
    return (len + 7) & ~7;
}

static inline unsigned int dir_info_size( FILE_INFORMATION_CLASS class, unsigned int len )
{
    switch (class)
    {
    case FileDirectoryInformation:
        return offsetof( FILE_DIRECTORY_INFORMATION, FileName[len] );
    case FileBothDirectoryInformation:
        return offsetof( FILE_BOTH_DIRECTORY_INFORMATION, FileName[len] );
    case FileFullDirectoryInformation:
        return offsetof( FILE_FULL_DIRECTORY_INFORMATION, FileName[len] );
    case FileIdBothDirectoryInformation:
        return offsetof( FILE_ID_BOTH_DIRECTORY_INFORMATION, FileName[len] );
    case FileIdExtdBothDirectoryInformation:
        return offsetof( FILE_ID_EXTD_BOTH_DIRECTORY_INFORMATION, FileName[len] );
    case FileIdFullDirectoryInformation:
        return offsetof( FILE_ID_FULL_DIRECTORY_INFORMATION, FileName[len] );
    case FileIdGlobalTxDirectoryInformation:
        return offsetof( FILE_ID_GLOBAL_TX_DIR_INFORMATION, FileName[len] );
    case FileNamesInformation:
        return offsetof( FILE_NAMES_INFORMATION, FileName[len] );
    default:
        assert(0);
        return 0;
    }
}

static BOOL is_wildcard( WCHAR c )
{
    return c == '*' || c == '?' || c == '>' || c == '<' || c == '\"';
}

static inline BOOL has_wildcard( const UNICODE_STRING *mask )
{
    int i;

    if (!mask) return TRUE;
    for (i = 0; i < mask->Length / sizeof(WCHAR); i++)
        if (is_wildcard( mask->Buffer[i] )) return TRUE;

    return FALSE;
}

NTSTATUS errno_to_status( int err )
{
    TRACE( "errno = %d\n", err );
    switch (err)
    {
    case EAGAIN:    return STATUS_SHARING_VIOLATION;
    case EBADF:     return STATUS_INVALID_HANDLE;
    case EBUSY:     return STATUS_DEVICE_BUSY;
    case ENOSPC:    return STATUS_DISK_FULL;
    case EPERM:
    case EROFS:
    case EACCES:    return STATUS_ACCESS_DENIED;
    case ENOTDIR:   return STATUS_OBJECT_PATH_NOT_FOUND;
    case ENOENT:    return STATUS_OBJECT_NAME_NOT_FOUND;
    case EISDIR:    return STATUS_INVALID_DEVICE_REQUEST;
    case EMFILE:
    case ENFILE:    return STATUS_TOO_MANY_OPENED_FILES;
    case EINVAL:    return STATUS_INVALID_PARAMETER;
    case ENOTEMPTY: return STATUS_DIRECTORY_NOT_EMPTY;
    case EPIPE:     return STATUS_PIPE_DISCONNECTED;
    case EIO:       return STATUS_DEVICE_NOT_READY;
#ifdef ENOMEDIUM
    case ENOMEDIUM: return STATUS_NO_MEDIA_IN_DEVICE;
#endif
    case ENXIO:     return STATUS_NO_SUCH_DEVICE;
    case ENOTTY:
    case EOPNOTSUPP:return STATUS_NOT_SUPPORTED;
    case ECONNRESET:return STATUS_PIPE_DISCONNECTED;
    case EFAULT:    return STATUS_ACCESS_VIOLATION;
    case ESPIPE:    return STATUS_ILLEGAL_FUNCTION;
    case ELOOP:     return STATUS_REPARSE_POINT_NOT_RESOLVED;
#ifdef ETIME /* Missing on FreeBSD */
    case ETIME:     return STATUS_IO_TIMEOUT;
#endif
    case ENOEXEC:   /* ?? */
    case EEXIST:    /* ?? */
    default:
        FIXME( "Converting errno %d to STATUS_UNSUCCESSFUL\n", err );
        return STATUS_UNSUCCESSFUL;
    }
}


static int xattr_fremove( int filedes, const char *name )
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


static int xattr_fset( int filedes, const char *name, const void *value, size_t size )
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


/* On macOS, getxattr() is significantly slower than listxattr()
 * (even for files with no extended attributes).
 */
#ifdef __APPLE__
static BOOL xattr_exists( const char **path, int *filedes, const char *name )
{
    char xattrs[1024];
    ssize_t i = 0, ret;

    if (path)
        ret = listxattr( *path, xattrs, sizeof(xattrs), 0 );
    else
        ret = flistxattr( *filedes, xattrs, sizeof(xattrs), 0 );
    if (ret == -1)
        return errno == ERANGE;

    while (i < ret)
    {
        if (!strcmp( name, &xattrs[i] ))
            return TRUE;
        i += strlen(&xattrs[i]) + 1;
    }

    errno = ENOATTR;
    return FALSE;
}
#endif


static int xattr_get( const char *path, const char *name, void *value, size_t size )
{
#ifdef __APPLE__
    if (!xattr_exists( &path, NULL, name ))
        return -1;
#endif

#ifdef HAVE_SYS_XATTR_H
# ifdef XATTR_ADDITIONAL_OPTIONS
    return getxattr( path, name, value, size, 0, 0 );
# else
    return getxattr( path, name, value, size );
# endif
#elif defined(HAVE_SYS_EXTATTR_H)
    return extattr_get_file( path, EXTATTR_NAMESPACE_USER, &name[XATTR_USER_PREFIX_LEN],
                             value, size );
#else
    errno = ENOSYS;
    return -1;
#endif
}


static int xattr_fget( int filedes, const char *name, void *value, size_t size )
{
#ifdef __APPLE__
    if (!xattr_exists( NULL, &filedes, name ))
        return -1;
#endif

#ifdef HAVE_SYS_XATTR_H
# ifdef XATTR_ADDITIONAL_OPTIONS
    return fgetxattr( filedes, name, value, size, 0, 0 );
# else
    int ret = fgetxattr( filedes, name, value, size );
#  ifdef __linux__
    /* WineExplorer B369: a descriptor opened with O_PATH (the server gives one to a handle that may not read or
     * write) has no fgetxattr; its /proc name leads to the same inode */
    if (ret == -1 && errno == EBADF)
    {
        char path[32];
        snprintf( path, sizeof(path), "/proc/self/fd/%d", filedes );
        ret = getxattr( path, name, value, size );
    }
#  endif
    return ret;
# endif
#elif defined(HAVE_SYS_EXTATTR_H)
    return extattr_get_fd( filedes, EXTATTR_NAMESPACE_USER, &name[XATTR_USER_PREFIX_LEN],
                           value, size );
#else
    errno = ENOSYS;
    return -1;
#endif
}


/* get space from the current directory data buffer, allocating a new one if necessary */
static void *get_dir_data_space( struct dir_data *data, unsigned int size )
{
    struct dir_data_buffer *buffer = data->buffer;
    void *ret;

    if (!buffer || size > buffer->size - buffer->pos)
    {
        unsigned int new_size = buffer ? buffer->size * 2 : dir_data_buffer_initial_size;
        if (new_size < size) new_size = size;
        if (!(buffer = malloc( offsetof( struct dir_data_buffer, data[new_size] ) ))) return NULL;
        buffer->pos  = 0;
        buffer->size = new_size;
        buffer->next = data->buffer;
        data->buffer = buffer;
    }
    ret = buffer->data + buffer->pos;
    buffer->pos += size;
    return ret;
}

/* add a string to the directory data buffer */
static const char *add_dir_data_nameA( struct dir_data *data, const char *name )
{
    /* keep buffer data WCHAR-aligned */
    char *ptr = get_dir_data_space( data, (strlen( name ) + sizeof(WCHAR)) & ~(sizeof(WCHAR) - 1) );
    if (ptr) strcpy( ptr, name );
    return ptr;
}

/* add a Unicode string to the directory data buffer */
static const WCHAR *add_dir_data_nameW( struct dir_data *data, const WCHAR *name )
{
    WCHAR *ptr = get_dir_data_space( data, (wcslen( name ) + 1) * sizeof(WCHAR) );
    if (ptr) wcscpy( ptr, name );
    return ptr;
}

/* add an entry to the directory names array */
static BOOL add_dir_data_names( struct dir_data *data, const WCHAR *long_name,
                                const WCHAR *short_name, const char *unix_name )
{
    static const WCHAR empty[1];
    struct dir_data_names *names = data->names;

    if (data->count >= data->size)
    {
        unsigned int new_size = max( data->size * 2, dir_data_names_initial_size );

        if (!(names = realloc( names, new_size * sizeof(*names) ))) return FALSE;
        data->size  = new_size;
        data->names = names;
    }

    if (short_name[0])
    {
        if (!(names[data->count].short_name = add_dir_data_nameW( data, short_name ))) return FALSE;
    }
    else names[data->count].short_name = empty;

    if (!(names[data->count].long_name = add_dir_data_nameW( data, long_name ))) return FALSE;
    if (!(names[data->count].unix_name = add_dir_data_nameA( data, unix_name ))) return FALSE;
    data->count++;
    return TRUE;
}

/* free the complete directory data structure */
static void free_dir_data( struct dir_data *data )
{
    struct dir_data_buffer *buffer, *next;

    if (!data) return;

    for (buffer = data->buffer; buffer; buffer = next)
    {
        next = buffer->next;
        free( buffer );
    }
    free( data->names );
    free( data->mask.Buffer );
    free( data );
}


/* support for a directory queue for filesystem searches */

struct dir_name
{
    struct list entry;
    char name[1];
};

static NTSTATUS add_dir_to_queue( struct list *queue, const char *name )
{
    int len = strlen( name ) + 1;
    struct dir_name *dir = malloc( offsetof( struct dir_name, name[len] ));
    if (!dir) return STATUS_NO_MEMORY;
    strcpy( dir->name, name );
    list_add_tail( queue, &dir->entry );
    return STATUS_SUCCESS;
}

static NTSTATUS next_dir_in_queue( struct list *queue, char *name )
{
    struct list *head = list_head( queue );
    if (head)
    {
        struct dir_name *dir = LIST_ENTRY( head, struct dir_name, entry );
        strcpy( name, dir->name );
        list_remove( &dir->entry );
        free( dir );
        return STATUS_SUCCESS;
    }
    return STATUS_OBJECT_NAME_NOT_FOUND;
}

static void flush_dir_queue( struct list *queue )
{
    struct list *head;

    while ((head = list_head( queue )))
    {
        struct dir_name *dir = LIST_ENTRY( head, struct dir_name, entry );
        list_remove( &dir->entry );
        free( dir );
    }
}


#if defined(HAVE_GETATTRLIST) && defined(ATTR_VOL_CAPABILITIES) && \
    defined(VOL_CAPABILITIES_FORMAT) && defined(VOL_CAP_FMT_CASE_SENSITIVE)

#ifdef __ANDROID__

static char *unescape_field( char *str )
{
    char *in, *out;

    for (in = out = str; *in; in++, out++)
    {
        *out = *in;
        if (in[0] == '\\')
        {
            if (in[1] == '\\')
            {
                out[0] = '\\';
                in++;
            }
            else if (in[1] == '0' && in[2] == '4' && in[3] == '0')
            {
                out[0] = ' ';
                in += 3;
            }
            else if (in[1] == '0' && in[2] == '1' && in[3] == '1')
            {
                out[0] = '\t';
                in += 3;
            }
            else if (in[1] == '0' && in[2] == '1' && in[3] == '2')
            {
                out[0] = '\n';
                in += 3;
            }
            else if (in[1] == '1' && in[2] == '3' && in[3] == '4')
            {
                out[0] = '\\';
                in += 3;
            }
        }
    }
    *out = '\0';

    return str;
}

static inline char *get_field( char **str )
{
    char *ret;

    ret = strsep( str, " \t" );
    if (*str) *str += strspn( *str, " \t" );

    return ret;
}
/************************************************************************
 *                    getmntent_replacement
 *
 * getmntent replacement for Android.
 *
 * NB returned static buffer is not thread safe; protect with mnt_mutex.
 */
static struct mntent *getmntent_replacement( FILE *f )
{
    static struct mntent entry;
    static char buf[4096];
    char *p, *start;

    do
    {
        if (!fgets( buf, sizeof(buf), f )) return NULL;
        p = strchr( buf, '\n' );
        if (p) *p = '\0';
        else /* Partially unread line, move file ptr to end */
        {
            char tmp[1024];
            while (fgets( tmp, sizeof(tmp), f ))
                if (strchr( tmp, '\n' )) break;
        }
        start = buf + strspn( buf, " \t" );
    } while (start[0] == '\0' || start[0] == '#');

    p = get_field( &start );
    entry.mnt_fsname = p ? unescape_field( p ) : (char *)"";

    p = get_field( &start );
    entry.mnt_dir = p ? unescape_field( p ) : (char *)"";

    p = get_field( &start );
    entry.mnt_type = p ? unescape_field( p ) : (char *)"";

    p = get_field( &start );
    entry.mnt_opts = p ? unescape_field( p ) : (char *)"";

    p = get_field( &start );
    entry.mnt_freq = p ? atoi(p) : 0;

    p = get_field( &start );
    entry.mnt_passno = p ? atoi(p) : 0;

    return &entry;
}
#define getmntent getmntent_replacement
#endif

static pthread_mutex_t mnt_mutex = PTHREAD_MUTEX_INITIALIZER;

/***********************************************************************
 *           get_device_mount_point
 *
 * Return the current mount point for a device.
 */
static char *get_device_mount_point( dev_t dev )
{
    char *ret = NULL;

#ifdef linux
    FILE *f;

    mutex_lock( &mnt_mutex );

#ifdef __ANDROID__
    if ((f = fopen( "/proc/mounts", "r" )))
#else
    if ((f = fopen( "/etc/mtab", "r" )))
#endif
    {
        struct mntent *entry;
        struct stat st;
        char *p, *device;

        while ((entry = getmntent( f )))
        {
            /* don't even bother stat'ing network mounts, there's no meaningful device anyway */
            if (!strcmp( entry->mnt_type, "nfs" ) ||
                !strcmp( entry->mnt_type, "cifs" ) ||
                !strcmp( entry->mnt_type, "smbfs" ) ||
                !strcmp( entry->mnt_type, "ncpfs" )) continue;

            if (!strcmp( entry->mnt_type, "supermount" ))
            {
                if ((device = strstr( entry->mnt_opts, "dev=" )))
                {
                    device += 4;
                    if ((p = strchr( device, ',' ))) *p = 0;
                }
            }
            else if (!stat( entry->mnt_fsname, &st ) && S_ISREG(st.st_mode))
            {
                /* if device is a regular file check for a loop mount */
                if ((device = strstr( entry->mnt_opts, "loop=" )))
                {
                    device += 5;
                    if ((p = strchr( device, ',' ))) *p = 0;
                }
            }
            else device = entry->mnt_fsname;

            if (device && !stat( device, &st ) && S_ISBLK(st.st_mode) && st.st_rdev == dev)
            {
                ret = strdup( entry->mnt_dir );
                break;
            }
        }
        fclose( f );
    }
    mutex_unlock( &mnt_mutex );
#elif defined(__APPLE__) || defined(__FreeBSD__) || defined(__FreeBSD_kernel__)
    struct statfs *entry;
    struct stat st;
    int i, size;

    mutex_lock( &mnt_mutex );

    size = getmntinfo( &entry, MNT_NOWAIT );
    for (i = 0; i < size; i++)
    {
        if (stat( entry[i].f_mntfromname, &st ) == -1) continue;
        if (S_ISBLK(st.st_mode) && st.st_rdev == dev)
        {
            ret = strdup( entry[i].f_mntonname );
            break;
        }
    }
    mutex_unlock( &mnt_mutex );
#else
    static int warned;
    if (!warned++) FIXME( "unmounting devices not supported on this platform\n" );
#endif
    return ret;
}

static pthread_mutex_t fs_cache_mutex = PTHREAD_MUTEX_INITIALIZER;

struct get_fsid
{
    ULONG size;
    dev_t dev;
    fsid_t fsid;
};

struct fs_cache
{
    dev_t dev;
    fsid_t fsid;
    BOOLEAN case_sensitive;
} fs_cache[64];

struct vol_caps
{
    ULONG size;
    vol_capabilities_attr_t caps;
};

/***********************************************************************
 *           look_up_fs_cache
 *
 * Checks if the specified file system is in the cache.
 */
static struct fs_cache *look_up_fs_cache( dev_t dev )
{
    int i;
    for (i = 0; i < ARRAY_SIZE( fs_cache ); i++)
        if (fs_cache[i].dev == dev)
            return fs_cache+i;
    return NULL;
}

/***********************************************************************
 *           add_fs_cache
 *
 * Adds the specified file system to the cache.
 */
static void add_fs_cache( dev_t dev, fsid_t fsid, BOOLEAN case_sensitive )
{
    int i;
    struct fs_cache *entry = look_up_fs_cache( dev );
    static int once = 0;
    if (entry)
    {
        /* Update the cache */
        entry->fsid = fsid;
        entry->case_sensitive = case_sensitive;
        return;
    }

    /* Add a new entry */
    for (i = 0; i < ARRAY_SIZE( fs_cache ); i++)
        if (fs_cache[i].dev == 0)
        {
            /* This entry is empty, use it */
            fs_cache[i].dev = dev;
            fs_cache[i].fsid = fsid;
            fs_cache[i].case_sensitive = case_sensitive;
            return;
        }

    /* Cache is out of space, warn */
    if (!once++)
        WARN( "FS cache is out of space, expect performance problems\n" );
}

/***********************************************************************
 *           get_dir_case_sensitivity_attr
 *
 * Checks if the volume containing the specified directory is case
 * sensitive or not. Uses getattrlist(2)/getattrlistat(2).
 */
static int get_dir_case_sensitivity_attr( int root_fd, const char *dir )
{
    BOOLEAN ret = FALSE;
    char *mntpoint;
    struct attrlist attr;
    struct vol_caps caps;
    struct get_fsid get_fsid;
    struct fs_cache *entry;

    /* First get the FS ID of the volume */
    attr.bitmapcount = ATTR_BIT_MAP_COUNT;
    attr.reserved = 0;
    attr.commonattr = ATTR_CMN_DEVID|ATTR_CMN_FSID;
    attr.volattr = attr.dirattr = attr.fileattr = attr.forkattr = 0;
    get_fsid.size = 0;
    if (getattrlistat( root_fd, dir, &attr, &get_fsid, sizeof(get_fsid), 0 ) != 0 ||
        get_fsid.size != sizeof(get_fsid))
        return -1;

    /* Try to look it up in the cache */
    mutex_lock( &fs_cache_mutex );
    entry = look_up_fs_cache( get_fsid.dev );
    if (entry && !memcmp( &entry->fsid, &get_fsid.fsid, sizeof(fsid_t) ))
    {
        /* Cache lookup succeeded */
        ret = entry->case_sensitive;
        goto done;
    }

    /* Cache is stale at this point, we have to update it */
    mntpoint = get_device_mount_point( get_fsid.dev );
    /* Now look up the case-sensitivity */
    attr.commonattr = 0;
    attr.volattr = ATTR_VOL_INFO|ATTR_VOL_CAPABILITIES;
    if (getattrlist( mntpoint, &attr, &caps, sizeof(caps), 0 ) < 0)
    {
        free( mntpoint );
        add_fs_cache( get_fsid.dev, get_fsid.fsid, TRUE );
        ret = TRUE;
        goto done;
    }
    free( mntpoint );
    if (caps.size == sizeof(caps) &&
        (caps.caps.valid[VOL_CAPABILITIES_FORMAT] &
         (VOL_CAP_FMT_CASE_SENSITIVE | VOL_CAP_FMT_CASE_PRESERVING)) ==
        (VOL_CAP_FMT_CASE_SENSITIVE | VOL_CAP_FMT_CASE_PRESERVING))
    {
        if ((caps.caps.capabilities[VOL_CAPABILITIES_FORMAT] &
            VOL_CAP_FMT_CASE_SENSITIVE) != VOL_CAP_FMT_CASE_SENSITIVE)
            ret = FALSE;
        else
            ret = TRUE;
        /* Update the cache */
        add_fs_cache( get_fsid.dev, get_fsid.fsid, ret );
        goto done;
    }

done:
    mutex_unlock( &fs_cache_mutex );
    return ret;
}
#endif

/***********************************************************************
 *           get_dir_case_sensitivity_stat
 *
 * Checks if the volume containing the specified directory is case
 * sensitive or not. Uses (f)statfs(2), statvfs(2), fstatat(2), or ioctl(2).
 */
static BOOLEAN get_dir_case_sensitivity_stat( int root_fd, const char *dir )
{
#if defined(__APPLE__) || defined(__FreeBSD__) || defined(__FreeBSD_kernel__)
    struct statfs stfs;
    int fd;

    if ((fd = openat( root_fd, dir, O_RDONLY )) == -1) return TRUE;
    if (fstatfs( fd, &stfs ) == -1)
    {
        close( fd );
        return TRUE;
    }
    close( fd );
    /* Assume these file systems are always case insensitive.*/
    if (!strcmp( stfs.f_fstypename, "fusefs" ) &&
        !strncmp( stfs.f_mntfromname, "ciopfs", 5 ))
        return FALSE;
    /* msdosfs was case-insensitive since FreeBSD 8, if not earlier */
    if (!strcmp( stfs.f_fstypename, "msdosfs" ) ||
        /* older CIFS protocol versions uppercase filename on the client,
         * newer versions should be case-insensitive on the server anyway */
        !strcmp( stfs.f_fstypename, "smbfs" ))
        return FALSE;
    /* no ntfs-3g: modern fusefs has no way to report the filesystem on FreeBSD
     * no cd9660 or udf, they're case-sensitive on FreeBSD
     */
#ifdef __APPLE__
    if (!strcmp( stfs.f_fstypename, "msdos" ) ||
        !strcmp( stfs.f_fstypename, "cd9660" ) ||
        !strcmp( stfs.f_fstypename, "udf" ) ||
        !strcmp( stfs.f_fstypename, "ntfs" ))
        return FALSE;
     if (!strcmp( stfs.f_fstypename, "hfs" ) && (stfs.f_fssubtype == 0 ||
                                                 stfs.f_fssubtype == 1 ||
                                                 stfs.f_fssubtype == 128))
        return FALSE;
#endif
    return TRUE;

#elif defined(__linux__)
    BOOLEAN sens = TRUE;
    struct statfs stfs;
    struct stat st;
    int fd, flags;

    if ((fd = openat( root_fd, dir, O_RDONLY | O_NONBLOCK )) == -1)
        return TRUE;

    if (ioctl( fd, EXT2_IOC_GETFLAGS, &flags ) != -1 && (flags & EXT4_CASEFOLD_FL))
    {
        sens = FALSE;
    }
    else if (fstatfs( fd, &stfs ) == 0 &&                          /* CIOPFS is case insensitive.  Instead of */
             stfs.f_type == 0x65735546 /* FUSE_SUPER_MAGIC */ &&   /* parsing mtab to discover if the FUSE FS */
             fstatat( fd, ".ciopfs", &st, AT_NO_AUTOMOUNT ) == 0)  /* is CIOPFS, look for .ciopfs in the dir. */
    {
        sens = FALSE;
    }

    close( fd );
    return sens;
#else
    return TRUE;
#endif
}


/***********************************************************************
 *           get_dir_case_sensitivity
 *
 * Checks if the volume containing the specified directory is case
 * sensitive or not. Uses multiple methods, depending on platform.
 */
static BOOLEAN get_dir_case_sensitivity( int root_fd, const char *dir )
{
#if defined(HAVE_GETATTRLIST) && defined(ATTR_VOL_CAPABILITIES) && \
    defined(VOL_CAPABILITIES_FORMAT) && defined(VOL_CAP_FMT_CASE_SENSITIVE)
    int case_sensitive = get_dir_case_sensitivity_attr( root_fd, dir );
    if (case_sensitive != -1) return case_sensitive;
#endif
    return get_dir_case_sensitivity_stat( root_fd, dir );
}


/***********************************************************************
 *           is_hidden_file
 *
 * Check if the specified file should be hidden based on its unix path and the show dot files option.
 */
static BOOL is_hidden_file( const char *name )
{
    const char *p;

    if (show_dot_files) return FALSE;

    p = name + strlen( name );
    while (p > name && p[-1] == '/') p--;
    while (p > name && p[-1] != '/') p--;
    if (*p++ != '.') return FALSE;
    if (!*p || *p == '/') return FALSE;  /* "." directory */
    if (*p++ != '.') return TRUE;
    if (!*p || *p == '/') return FALSE;  /* ".." directory */
    return TRUE;
}


/***********************************************************************
 *           hash_short_file_name
 *
 * Transform a Unix file name into a hashed DOS name. If the name is not a valid
 * DOS name, it is replaced by a hashed version that fits in 8.3 format.
 * 'buffer' must be at least 12 characters long.
 * Returns length of short name in bytes; short name is NOT null-terminated.
 */
static ULONG hash_short_file_name( const WCHAR *name, int length, LPWSTR buffer )
{
    static const char hash_chars[32] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ012345";

    LPCWSTR p, ext, end = name + length;
    LPWSTR dst;
    unsigned short hash;
    int i;

    /* Compute the hash code of the file name */
    /* If you know something about hash functions, feel free to */
    /* insert a better algorithm here... */
    if (!is_case_sensitive)
    {
        for (p = name, hash = 0xbeef; p < end - 1; p++)
            hash = (hash<<3) ^ (hash>>5) ^ towlower(*p) ^ (towlower(p[1]) << 8);
        hash = (hash<<3) ^ (hash>>5) ^ towlower(*p); /* Last character */
    }
    else
    {
        for (p = name, hash = 0xbeef; p < end - 1; p++)
            hash = (hash << 3) ^ (hash >> 5) ^ *p ^ (p[1] << 8);
        hash = (hash << 3) ^ (hash >> 5) ^ *p;  /* Last character */
    }

    /* Find last dot for start of the extension */
    p = name;
    while (*p == '.') ++p;
    for (p = p + 1, ext = NULL; p < end - 1; p++) if (*p == '.') ext = p;

    /* Copy first 4 chars, replacing invalid chars with '_' */
    for (i = 4, p = name, dst = buffer; i > 0; p++)
    {
        if (p == end || p == ext) break;
        if (*p == '.') continue;
        *dst++ = is_invalid_dos_char(*p) ? '_' : *p;
        i--;
    }
    /* Pad to 5 chars with '~' */
    while (i-- >= 0) *dst++ = '~';

    /* Insert hash code converted to 3 ASCII chars */
    *dst++ = hash_chars[(hash >> 10) & 0x1f];
    *dst++ = hash_chars[(hash >> 5) & 0x1f];
    *dst++ = hash_chars[hash & 0x1f];

    /* Copy the first 3 chars of the extension (if any) */
    if (ext)
    {
        *dst++ = '.';
        for (i = 3, ext++; (i > 0) && ext < end; i--, ext++)
            *dst++ = is_invalid_dos_char(*ext) ? '_' : *ext;
    }
    return dst - buffer;
}


/***********************************************************************
 *           match_filename_part
 *
 * Recursive helper for match_filename().
 *
 */
static BOOLEAN match_filename_part( const WCHAR *name, const WCHAR *name_end, const WCHAR *mask, const WCHAR *mask_end )
{
    WCHAR c;

    while (name < name_end && mask < mask_end)
    {
        switch(*mask)
        {
        case '*':
            mask++;
            while (mask < mask_end && *mask == '*') mask++;  /* Skip consecutive '*' */
            if (mask == mask_end) return TRUE; /* end of mask is all '*', so match */

            while (name < name_end)
            {
                c = *mask == '"' ? '.' : *mask;
                if (!is_wildcard(c))
                {
                    if (is_case_sensitive)
                        while (name < name_end && (*name != c)) name++;
                    else
                        while (name < name_end && (towupper(*name) != towupper(c))) name++;
                }
                if (match_filename_part( name, name_end, mask, mask_end )) return TRUE;
                ++name;
            }
            break;
        case '<':
        {
            const WCHAR *next_dot;
            BOOL had_dot = FALSE;

            ++mask;
            while (name < name_end)
            {
                next_dot = name;
                while (next_dot < name_end && *next_dot != '.') ++next_dot;
                if (next_dot == name_end && had_dot) break;
                if (next_dot < name_end)
                {
                    had_dot = TRUE;
                    ++next_dot;
                }
                if (mask < mask_end)
                {
                    while (name < next_dot)
                    {
                        c = *mask == '"' ? '.' : *mask;
                        if (!is_wildcard(c))
                        {
                            if (is_case_sensitive)
                                while (name < next_dot && (*name != c)) name++;
                            else
                                while (name < next_dot && (towupper(*name) != towupper(c))) name++;
                        }
                        if (match_filename_part( name, name_end, mask, mask_end )) return TRUE;
                        ++name;
                    }
                }
                name = next_dot;
            }
            break;
        }
        case '?':
            mask++;
            name++;
            break;
        case '>':
            mask++;
            if (*name == '.')
            {
                while (mask < mask_end && *mask == '>') mask++;
                if (mask == mask_end) name++;
            }
            else name++;
            break;
        default:
            c = *mask == '"' ? '.' : *mask;
            if (is_case_sensitive && c != *name) return FALSE;
            if (!is_case_sensitive && towupper(c) != towupper(*name)) return FALSE;
            mask++;
            name++;
            break;
        }
    }
    while (mask < mask_end && (*mask == '*' || *mask == '<' || *mask == '"' || *mask == '>'))
        mask++;
    return (name == name_end && mask == mask_end);
}


/***********************************************************************
 *           match_filename
 *
 * Check a file name against a mask.
 *
 */
static BOOLEAN match_filename( const WCHAR *name, int length, const UNICODE_STRING *mask_str )
{
    /* Special handling for parent directory. */
    if (length == 2 && name[0] == '.' && name[1] == '.') --length;

    return match_filename_part( name, name + length, mask_str->Buffer,
                                mask_str->Buffer + mask_str->Length / sizeof(WCHAR));
}


/***********************************************************************
 *           is_legal_8dot3_name
 *
 * Simplified version of RtlIsNameLegalDOS8Dot3.
 */
static BOOLEAN is_legal_8dot3_name( const WCHAR *name, int len )
{
    static const WCHAR invalid_chars[] = { INVALID_DOS_CHARS,':','/','\\',0 };
    int i, dot = -1;

    if (len > 12) return FALSE;

    /* a starting . is invalid, except for . and .. */
    if (len > 0 && name[0] == '.') return (len == 1 || (len == 2 && name[1] == '.'));

    for (i = 0; i < len; i++)
    {
        if (name[i] > 0x7f) return FALSE;
        if (wcschr( invalid_chars, name[i] )) return FALSE;
        if (name[i] == '.')
        {
            if (dot != -1) return FALSE;
            dot = i;
        }
    }

    if (dot == -1) return (len <= 8);
    if (dot > 8) return FALSE;
    return (len - dot > 1 && len - dot < 5);
}


/***********************************************************************
 *           append_entry
 *
 * Add a file to the directory data if it matches the mask.
 */
static BOOL append_entry( struct dir_data *data, const char *long_name,
                          const char *short_name, const UNICODE_STRING *mask )
{
    int long_len, short_len;
    WCHAR long_nameW[MAX_DIR_ENTRY_LEN + 1];
    WCHAR short_nameW[13];

    long_len = ntdll_umbstowcs( long_name, strlen(long_name), long_nameW, ARRAY_SIZE(long_nameW) );
    if (long_len == ARRAY_SIZE(long_nameW)) return TRUE;
    if (long_nameW[long_len - 1] == '?') --long_len;
    long_nameW[long_len] = 0;

    if (short_name)
    {
        short_len = ntdll_umbstowcs( short_name, strlen(short_name),
                                     short_nameW, ARRAY_SIZE( short_nameW ) - 1 );
    }
    else  /* generate a short name if necessary */
    {
        short_len = 0;
        if (!is_legal_8dot3_name( long_nameW, long_len ))
            short_len = hash_short_file_name( long_nameW, long_len, short_nameW );
    }
    short_nameW[short_len] = 0;
    wcsupr( short_nameW );

    TRACE( "long %s short %s mask %s\n",
           debugstr_w( long_nameW ), debugstr_w( short_nameW ), debugstr_us( mask ));

    if (mask && !match_filename( long_nameW, long_len, mask ))
    {
        if (!short_len) return TRUE;  /* no short name to match */
        if (!match_filename( short_nameW, short_len, mask )) return TRUE;
    }

    return add_dir_data_names( data, long_nameW, short_nameW, long_name );
}


/* fetch the attributes of a file */
static inline ULONG get_file_attributes( const struct stat *st )
{
    ULONG attr;

    if (S_ISDIR(st->st_mode))
        attr = FILE_ATTRIBUTE_DIRECTORY;
    else
        attr = FILE_ATTRIBUTE_ARCHIVE;
    if (!(st->st_mode & (S_IWUSR | S_IWGRP | S_IWOTH)))
        attr |= FILE_ATTRIBUTE_READONLY;
    return attr;
}


/* decode the xattr-stored DOS attributes */
static int parse_samba_dos_attrib_data( char *data, int len, BOOL is_dir )
{
    char *end;
    int val;

    if (len > 2 && data[0] == '0' && data[1] == 'x')
    {
        data[len] = 0;
        val = strtol( data, &end, 16 );
        if (!*end) return val & (is_dir ? XATTR_DIR_ATTRIBS_MASK : XATTR_ATTRIBS_MASK);
    }
    else
    {
        /* Directory queries no longer serialize this diagnostic. */
        static LONG once;
        if (!InterlockedExchange( &once, 1 ))
            FIXME( "Unhandled " SAMBA_XATTR_DOS_ATTRIB " extended attribute value.\n" );
    }
    return 0;
}


static BOOL fd_is_mount_point( int fd, const struct stat *st )
{
    struct stat parent;
    return S_ISDIR( st->st_mode ) && !fstatat( fd, "..", &parent, 0 )
            && (parent.st_dev != st->st_dev || parent.st_ino == st->st_ino);
}


static unsigned int server_get_unix_name( HANDLE handle, char **unix_name );


/* get the stat info and file attributes for a file (by file descriptor) */
static int fd_get_file_info( HANDLE handle, int fd, unsigned int options,
                             struct stat *st, ULONG *attr, ULONG *reparse_tag )
{
    char buffer[MAXIMUM_REPARSE_DATA_BUFFER_SIZE];
    char attr_data[65];
    int attr_len, ret;

    *attr = 0;
    ret = fstat( fd, st );
    if (ret == -1) return ret;
    *attr |= get_file_attributes( st );
    if (reparse_tag) *reparse_tag = 0;
    /* consider mount points to be reparse points (IO_REPARSE_TAG_MOUNT_POINT) */
    if (options & FILE_OPEN_REPARSE_POINT)
    {
        if (fd_is_mount_point( fd, st ))
        {
            *attr |= FILE_ATTRIBUTE_REPARSE_POINT;
            if (reparse_tag) *reparse_tag = IO_REPARSE_TAG_MOUNT_POINT;
        }
    }

    attr_len = xattr_fget( fd, XATTR_REPARSE, buffer, sizeof(buffer) );
    if (attr_len >= 0 && attr_len >= sizeof(ULONG))
    {
        *attr |= FILE_ATTRIBUTE_REPARSE_POINT;
        if (reparse_tag) memcpy( reparse_tag, buffer, sizeof(ULONG) );
    }

    attr_len = xattr_fget( fd, SAMBA_XATTR_DOS_ATTRIB, attr_data, sizeof(attr_data)-1 );
    if (attr_len != -1)
        *attr |= parse_samba_dos_attrib_data( attr_data, attr_len, S_ISDIR( st->st_mode ) );
    else
    {
        if (errno == ENOTSUP) return ret;
#ifdef ENODATA
        if (errno == ENODATA) return ret;
#endif
#ifdef ENOATTR
        if (errno == ENOATTR) return ret;
#endif
        WARN( "Failed to get extended attribute " SAMBA_XATTR_DOS_ATTRIB ". errno %d (%s)\n",
              errno, strerror( errno ) );
    }
    return ret;
}


static int fd_store_dos_attrib( int fd, UINT attr, BOOL set )
{
    /* encode the attributes in Samba 3 ASCII format. Samba 4 has extended
     * this format with more features, but retains compatibility with the
     * earlier format. */
    char data[11];
    int len = snprintf( data, sizeof(data), "0x%x", attr );

    if (set) return xattr_fset( fd, SAMBA_XATTR_DOS_ATTRIB, data, len );
    return xattr_fremove( fd, SAMBA_XATTR_DOS_ATTRIB );
}


static BOOL is_no_xattr_error( int err )
{
#ifdef ENODATA
    if (err == ENODATA) return TRUE;
#endif
#ifdef ENOATTR
    if (err == ENOATTR) return TRUE;
#endif
    return FALSE;
}


static int fd_set_dos_attrib( int fd, UINT attr, BOOL force_set, BOOL is_dir )
{
    char data[64];
    struct stat st;
    int ret, err;

    /* we only store the HIDDEN and SYSTEM attributes, and READONLY of a directory */
    attr &= is_dir ? XATTR_DIR_ATTRIBS_MASK : XATTR_ATTRIBS_MASK;
    force_set = force_set || attr != 0;

    if ((ret = fd_store_dos_attrib( fd, attr, force_set )) != -1 || errno != EACCES || is_dir) return ret;

    /* a read-only file does not take an extended attribute, not even from its owner, except root */
    if (!force_set && xattr_fget( fd, SAMBA_XATTR_DOS_ATTRIB, data, sizeof(data) ) == -1 && is_no_xattr_error( errno ))
        return 0;
    if (fstat( fd, &st ) == -1 || (st.st_mode & S_IWUSR) || fchmod( fd, st.st_mode | S_IWUSR ) == -1)
    {
        errno = EACCES;
        return -1;
    }
    ret = fd_store_dos_attrib( fd, attr, force_set );
    err = errno;
    fchmod( fd, st.st_mode );
    errno = err;
    return ret;
}


static void store_dos_attrib( int fd, UINT attr, BOOL force_set, BOOL is_dir )
{
    if (fd_set_dos_attrib( fd, attr, force_set, is_dir ) == -1 && errno != ENOTSUP)
        WARN( "Failed to set extended attribute " SAMBA_XATTR_DOS_ATTRIB ". errno %d (%s)\n",
              errno, strerror( errno ) );
}


/* set the stat info and file attributes for a file (by file descriptor) */
static NTSTATUS fd_set_file_info( int fd, UINT attr, BOOL force_set_xattr )
{
    struct stat st;
    BOOL is_dir, attr_first;

    /* none at all, not even NORMAL: they stay as they are */
    if (!attr) return STATUS_SUCCESS;

    if (fstat( fd, &st ) == -1) return errno_to_status( errno );
    is_dir = S_ISDIR( st.st_mode );

    /* a file of ours that becomes read-only takes the extended attribute only before that */
    attr_first = !is_dir && (attr & FILE_ATTRIBUTE_READONLY) && (st.st_mode & S_IWUSR) && st.st_uid == geteuid();

    /* if the file has multiple names, we can't be sure that it is safe to not
       set the extended attribute, since any of the names could start with a dot */
    force_set_xattr = force_set_xattr || st.st_nlink > 1;

    if (is_dir)
    {
        /* the read-only marker goes into the xattr; the mode keeps the directory writable */
        if (!(attr & FILE_ATTRIBUTE_READONLY))
            st.st_mode |= (0600 | ((st.st_mode & 044) >> 1)) & (~start_umask);
    }
    else if (attr & FILE_ATTRIBUTE_READONLY)
        st.st_mode &= ~0222; /* clear write permission bits */
    else
    {
        /* add write permission only where we already have read permission */
        st.st_mode |= (0600 | ((st.st_mode & 044) >> 1)) & (~start_umask);
    }

    if (attr_first) store_dos_attrib( fd, attr, force_set_xattr, is_dir );
    if (fchmod( fd, st.st_mode ) == -1) return errno_to_status( errno );
    if (!attr_first) store_dos_attrib( fd, attr, force_set_xattr, is_dir );
    return STATUS_SUCCESS;
}


#ifdef __linux__
/* Linux 6.13 added dirfd-relative xattrs. Older build headers may not yet
 * expose the syscall number; these architectures share the same number. */
#if !defined(SYS_getxattrat) && (defined(__i386__) || defined(__aarch64__) || \
    (defined(__x86_64__) && !defined(__ILP32__)))
#define SYS_getxattrat 464
#endif

#ifdef SYS_getxattrat
static LONG no_getxattrat;
#else
static const LONG no_getxattrat = 1;
#endif

/* Kernels before 6.13 read the extended attributes of a directory's entry by its path only, and the way through
 * /proc/self/fd costs half of a listing again. A working directory of the thread's own needs no lock and no longer
 * path. Threads that are created by this one share it at first, but none uses it without its own unshare(). */
static BOOL enter_query_dir( int fd )
{
#ifdef SYS_unshare
    static LONG no_unshare;
    struct thread_data *data = get_thread_data();

    if (!__atomic_load_n( &no_getxattrat, __ATOMIC_RELAXED ) || __atomic_load_n( &no_unshare, __ATOMIC_RELAXED ))
        return FALSE;
    if (!data->private_cwd)
    {
        if (syscall( SYS_unshare, 0x200 /* CLONE_FS */ ) == -1)  /* refused in some containers */
        {
            __atomic_store_n( &no_unshare, 1, __ATOMIC_RELAXED );
            return FALSE;
        }
        data->private_cwd = TRUE;
    }
    if (fchdir( fd ) == -1) return FALSE;
    data->in_query_dir = TRUE;
    return TRUE;
#else
    return FALSE;
#endif
}

/* Don't stay in the directory: its file system could not be unmounted. Don't go back to the one before either,
 * a new thread's can be that of its creator's query. Nothing needs it once the process has started. */
static void leave_query_dir(void)
{
    get_thread_data()->in_query_dir = FALSE;
    chdir( "/" );
}

static int dir_xattr_get( int fd, const char *path, const char *name, void *value, size_t size,
                          char fd_path[PATH_MAX] )
{
    static LONG no_proc;
    int ret;

    if (get_thread_data()->in_query_dir) return xattr_get( path, name, value, size );
#ifdef SYS_getxattrat
    if (!__atomic_load_n( &no_getxattrat, __ATOMIC_RELAXED ))
    {
        /* getxattrat's UAPI puts the 64-bit user pointer first on all ABIs. */
        struct
        {
            uint64_t value;
            uint32_t size;
            uint32_t flags;
        } args = { (uintptr_t)value, size, 0 };
        ret = syscall( SYS_getxattrat, fd, path, 0, name, &args, sizeof(args) );
        if (ret != -1 || (errno != ENOSYS && errno != EPERM)) return ret;
        if (errno == ENOSYS) __atomic_store_n( &no_getxattrat, 1, __ATOMIC_RELAXED );
    }
#endif

    /* Without /proc, kernels before 6.13 have no cwd-free way to read entry
     * xattrs. List without the DOS attributes instead of serializing on cwd. */
    if (__atomic_load_n( &no_proc, __ATOMIC_RELAXED ))
    {
        errno = ENOTSUP;
        return -1;
    }
    /* Opening entries for fgetxattr can require extra permissions or have
     * side effects on devices; keep the pathname-based fallback. */
    if (!fd_path[0]) snprintf( fd_path, PATH_MAX, "/proc/self/fd/%d/%s", fd, path );
    if ((ret = xattr_get( fd_path, name, value, size )) == -1 && errno == ENOENT)
    {
        if (access( "/proc/self/fd", F_OK ) == -1 && errno == ENOENT)
        {
            if (!__atomic_exchange_n( &no_proc, 1, __ATOMIC_RELAXED ))
                WARN( "/proc is not mounted; directory listings omit DOS attributes from xattrs\n" );
            errno = ENOTSUP;
        }
        else errno = ENOENT;
    }
    return ret;
}
#endif

/* Use descriptor-relative stat calls for directory queries without changing cwd. */
static int get_file_info( int root_fd, const char *path, struct stat *st, ULONG *attr, ULONG *reparse_tag )
{
    char buffer[MAXIMUM_REPARSE_DATA_BUFFER_SIZE];
    size_t len = strlen( path );
    char *parent_path;
#ifdef __linux__
    char fd_path[PATH_MAX];
#endif
    char attr_data[65];
    int attr_len, ret;

    *attr = 0;
    ret = fstatat( root_fd, path, st, AT_SYMLINK_NOFOLLOW );
    if (ret == -1) return ret;
    if (reparse_tag) *reparse_tag = 0;
    if (S_ISLNK( st->st_mode ))
    {
        ret = fstatat( root_fd, path, st, 0 );
        if (ret == -1) return ret;
        /* is a symbolic link and a directory, consider these "reparse points" */
        if (S_ISDIR( st->st_mode ))
        {
            *attr |= FILE_ATTRIBUTE_REPARSE_POINT;
            if (reparse_tag) *reparse_tag = IO_REPARSE_TAG_LX_SYMLINK;
        }
    }
    else if (S_ISDIR( st->st_mode ) && (parent_path = malloc( len + 4 )))
    {
        struct stat parent_st;

        /* consider mount points to be reparse points (IO_REPARSE_TAG_MOUNT_POINT) */
        strcpy( parent_path, path );
        strcat( parent_path, "/.." );
        if (!fstatat( root_fd, parent_path, &parent_st, 0 )
                && (st->st_dev != parent_st.st_dev || st->st_ino == parent_st.st_ino))
        {
            *attr |= FILE_ATTRIBUTE_REPARSE_POINT;
            if (reparse_tag) *reparse_tag = IO_REPARSE_TAG_MOUNT_POINT;
        }

        free( parent_path );
    }
    *attr |= get_file_attributes( st );

#ifdef __linux__
    if (root_fd != AT_FDCWD && path[0] != '/')
    {
        fd_path[0] = 0;
        attr_len = dir_xattr_get( root_fd, path, XATTR_REPARSE, buffer, sizeof(buffer), fd_path );
    }
    else
#endif
        attr_len = xattr_get( path, XATTR_REPARSE, buffer, sizeof(buffer) );
    if (attr_len >= 0 && attr_len >= sizeof(ULONG))
    {
        *attr |= FILE_ATTRIBUTE_REPARSE_POINT;
        if (reparse_tag) memcpy( reparse_tag, buffer, sizeof(ULONG) );
    }

#ifdef __linux__
    if (root_fd != AT_FDCWD && path[0] != '/')
        attr_len = dir_xattr_get( root_fd, path, SAMBA_XATTR_DOS_ATTRIB, attr_data, sizeof(attr_data)-1, fd_path );
    else
#endif
        attr_len = xattr_get( path, SAMBA_XATTR_DOS_ATTRIB, attr_data, sizeof(attr_data)-1 );
    if (attr_len != -1)
        *attr |= parse_samba_dos_attrib_data( attr_data, attr_len, S_ISDIR( st->st_mode ) );
    else
    {
        if (is_hidden_file( path ))
            *attr |= FILE_ATTRIBUTE_HIDDEN;
        if (errno == ENOTSUP) return ret;
#ifdef ENODATA
        if (errno == ENODATA) return ret;
#endif
#ifdef ENOATTR
        if (errno == ENOATTR) return ret;
#endif
        WARN( "Failed to get extended attribute " SAMBA_XATTR_DOS_ATTRIB " from %s. errno %d (%s)\n",
              debugstr_a(path), errno, strerror( errno ) );
    }
    return ret;
}


#if defined(__ANDROID__) && !defined(HAVE_FUTIMENS)
static int futimens( int fd, const struct timespec spec[2] )
{
    return syscall( __NR_utimensat, fd, NULL, spec, 0 );
}
#define HAVE_FUTIMENS
#endif  /* __ANDROID__ */

#ifndef UTIME_OMIT
#define UTIME_OMIT ((1 << 30) - 2)
#endif

static BOOL set_file_times_precise( int fd, const LARGE_INTEGER *mtime,
                                    const LARGE_INTEGER *atime, NTSTATUS *status )
{
#ifdef HAVE_FUTIMENS
    struct timespec tv[2];

    tv[0].tv_sec = tv[1].tv_sec = 0;
    tv[0].tv_nsec = tv[1].tv_nsec = UTIME_OMIT;
    if (atime->QuadPart)
    {
        tv[0].tv_sec = atime->QuadPart / 10000000 - SECS_1601_TO_1970;
        tv[0].tv_nsec = (atime->QuadPart % 10000000) * 100;
    }
    if (mtime->QuadPart)
    {
        tv[1].tv_sec = mtime->QuadPart / 10000000 - SECS_1601_TO_1970;
        tv[1].tv_nsec = (mtime->QuadPart % 10000000) * 100;
    }
#ifdef __APPLE__
    if (!&futimens) return FALSE;
#endif
    if (futimens( fd, tv ) == -1) *status = errno_to_status( errno );
    else *status = STATUS_SUCCESS;
    return TRUE;
#else
    return FALSE;
#endif
}


static NTSTATUS set_file_times( int fd, const LARGE_INTEGER *mtime, const LARGE_INTEGER *atime )
{
    NTSTATUS status = STATUS_SUCCESS;
#if defined(HAVE_FUTIMES) || defined(HAVE_FUTIMESAT)
    struct timeval tv[2];
    struct stat st;
#endif

    if (set_file_times_precise( fd, mtime, atime, &status ))
        return status;

#if defined(HAVE_FUTIMES) || defined(HAVE_FUTIMESAT)
    if (!atime->QuadPart || !mtime->QuadPart)
    {

        tv[0].tv_sec = tv[0].tv_usec = 0;
        tv[1].tv_sec = tv[1].tv_usec = 0;
        if (!fstat( fd, &st ))
        {
            tv[0].tv_sec = st.st_atime;
            tv[1].tv_sec = st.st_mtime;
#ifdef HAVE_STRUCT_STAT_ST_ATIM
            tv[0].tv_usec = st.st_atim.tv_nsec / 1000;
#elif defined(HAVE_STRUCT_STAT_ST_ATIMESPEC)
            tv[0].tv_usec = st.st_atimespec.tv_nsec / 1000;
#endif
#ifdef HAVE_STRUCT_STAT_ST_MTIM
            tv[1].tv_usec = st.st_mtim.tv_nsec / 1000;
#elif defined(HAVE_STRUCT_STAT_ST_MTIMESPEC)
            tv[1].tv_usec = st.st_mtimespec.tv_nsec / 1000;
#endif
        }
    }
    if (atime->QuadPart)
    {
        tv[0].tv_sec = atime->QuadPart / 10000000 - SECS_1601_TO_1970;
        tv[0].tv_usec = (atime->QuadPart % 10000000) / 10;
    }
    if (mtime->QuadPart)
    {
        tv[1].tv_sec = mtime->QuadPart / 10000000 - SECS_1601_TO_1970;
        tv[1].tv_usec = (mtime->QuadPart % 10000000) / 10;
    }
#ifdef HAVE_FUTIMES
    if (futimes( fd, tv ) == -1) status = errno_to_status( errno );
#elif defined(HAVE_FUTIMESAT)
    if (futimesat( fd, NULL, tv ) == -1) status = errno_to_status( errno );
#endif

#else  /* HAVE_FUTIMES || HAVE_FUTIMESAT */
    FIXME( "setting file times not supported\n" );
    status = STATUS_NOT_IMPLEMENTED;
#endif
    return status;
}


static inline void get_file_times( const struct stat *st, LARGE_INTEGER *mtime, LARGE_INTEGER *ctime,
                                   LARGE_INTEGER *atime, LARGE_INTEGER *creation )
{
    mtime->QuadPart = ticks_from_time_t( st->st_mtime );
    ctime->QuadPart = ticks_from_time_t( st->st_ctime );
    atime->QuadPart = ticks_from_time_t( st->st_atime );
#ifdef HAVE_STRUCT_STAT_ST_MTIM
    mtime->QuadPart += st->st_mtim.tv_nsec / 100;
#elif defined(HAVE_STRUCT_STAT_ST_MTIMESPEC)
    mtime->QuadPart += st->st_mtimespec.tv_nsec / 100;
#endif
#ifdef HAVE_STRUCT_STAT_ST_CTIM
    ctime->QuadPart += st->st_ctim.tv_nsec / 100;
#elif defined(HAVE_STRUCT_STAT_ST_CTIMESPEC)
    ctime->QuadPart += st->st_ctimespec.tv_nsec / 100;
#endif
#ifdef HAVE_STRUCT_STAT_ST_ATIM
    atime->QuadPart += st->st_atim.tv_nsec / 100;
#elif defined(HAVE_STRUCT_STAT_ST_ATIMESPEC)
    atime->QuadPart += st->st_atimespec.tv_nsec / 100;
#endif
#ifdef HAVE_STRUCT_STAT_ST_BIRTHTIME
    creation->QuadPart = ticks_from_time_t( st->st_birthtime );
#ifdef HAVE_STRUCT_STAT_ST_BIRTHTIM
    creation->QuadPart += st->st_birthtim.tv_nsec / 100;
#elif defined(HAVE_STRUCT_STAT_ST_BIRTHTIMESPEC)
    creation->QuadPart += st->st_birthtimespec.tv_nsec / 100;
#endif
#elif defined(HAVE_STRUCT_STAT___ST_BIRTHTIME)
    creation->QuadPart = ticks_from_time_t( st->__st_birthtime );
#ifdef HAVE_STRUCT_STAT___ST_BIRTHTIM
    creation->QuadPart += st->__st_birthtim.tv_nsec / 100;
#endif
#else
    *creation = *mtime;
#endif
}


/* fill in the file information that depends on the stat and attribute info */
static NTSTATUS fill_file_info( const struct stat *st, ULONG attr, void *ptr,
                                FILE_INFORMATION_CLASS class )
{
    switch (class)
    {
    case FileBasicInformation:
        {
            FILE_BASIC_INFORMATION *info = ptr;

            get_file_times( st, &info->LastWriteTime, &info->ChangeTime,
                            &info->LastAccessTime, &info->CreationTime );
            info->FileAttributes = attr;
        }
        break;
    case FileStandardInformation:
        {
            FILE_STANDARD_INFORMATION *info = ptr;

            if ((info->Directory = S_ISDIR(st->st_mode)))
            {
                info->AllocationSize.QuadPart = 0;
                info->EndOfFile.QuadPart      = 0;
                info->NumberOfLinks           = 1;
            }
            else
            {
                info->AllocationSize.QuadPart = (ULONGLONG)st->st_blocks * 512;
                info->EndOfFile.QuadPart      = st->st_size;
                info->NumberOfLinks           = st->st_nlink;
            }
        }
        break;
    case FileInternalInformation:
        {
            FILE_INTERNAL_INFORMATION *info = ptr;
            info->IndexNumber.QuadPart = st->st_ino;
        }
        break;
    case FileEndOfFileInformation:
        {
            FILE_END_OF_FILE_INFORMATION *info = ptr;
            info->EndOfFile.QuadPart = S_ISDIR(st->st_mode) ? 0 : st->st_size;
        }
        break;
    case FileAllInformation:
        {
            FILE_ALL_INFORMATION *info = ptr;
            fill_file_info( st, attr, &info->BasicInformation, FileBasicInformation );
            fill_file_info( st, attr, &info->StandardInformation, FileStandardInformation );
            fill_file_info( st, attr, &info->InternalInformation, FileInternalInformation );
        }
        break;
    case FileNetworkOpenInformation:
        {
            FILE_NETWORK_OPEN_INFORMATION *info = ptr;
            get_file_times( st, &info->LastWriteTime, &info->ChangeTime,
                            &info->LastAccessTime, &info->CreationTime );
            info->FileAttributes = attr;
            if (S_ISDIR(st->st_mode))
            {
                info->AllocationSize.QuadPart = 0;
                info->EndOfFile.QuadPart      = 0;
            }
            else
            {
                info->AllocationSize.QuadPart = (ULONGLONG)st->st_blocks * 512;
                info->EndOfFile.QuadPart      = st->st_size;
            }
        }
        break;
    /* all directory structures start with the FileDirectoryInformation layout */
    case FileBothDirectoryInformation:
    case FileFullDirectoryInformation:
    case FileDirectoryInformation:
        {
            FILE_DIRECTORY_INFORMATION *info = ptr;

            get_file_times( st, &info->LastWriteTime, &info->ChangeTime,
                            &info->LastAccessTime, &info->CreationTime );
            if (S_ISDIR(st->st_mode))
            {
                info->AllocationSize.QuadPart = 0;
                info->EndOfFile.QuadPart      = 0;
            }
            else
            {
                info->AllocationSize.QuadPart = (ULONGLONG)st->st_blocks * 512;
                info->EndOfFile.QuadPart      = st->st_size;
            }
            info->FileAttributes = attr;
        }
        break;
    case FileIdFullDirectoryInformation:
        {
            FILE_ID_FULL_DIRECTORY_INFORMATION *info = ptr;
            info->FileId.QuadPart = st->st_ino;
            fill_file_info( st, attr, info, FileDirectoryInformation );
        }
        break;
    case FileIdBothDirectoryInformation:
        {
            FILE_ID_BOTH_DIRECTORY_INFORMATION *info = ptr;
            info->FileId.QuadPart = st->st_ino;
            fill_file_info( st, attr, info, FileDirectoryInformation );
        }
        break;
    case FileIdExtdBothDirectoryInformation:
        {
            FILE_ID_EXTD_BOTH_DIRECTORY_INFORMATION *info = ptr;
            memset( &info->FileId, 0, sizeof(info->FileId) );
            *(ULONGLONG *)&info->FileId = st->st_ino;
            fill_file_info( st, attr, info, FileDirectoryInformation );
        }
        break;
    case FileIdGlobalTxDirectoryInformation:
        {
            FILE_ID_GLOBAL_TX_DIR_INFORMATION *info = ptr;
            info->FileId.QuadPart = st->st_ino;
            fill_file_info( st, attr, info, FileDirectoryInformation );
        }
        break;

    default:
        return STATUS_INVALID_INFO_CLASS;
    }
    return STATUS_SUCCESS;
}


static unsigned int server_get_unix_name( HANDLE handle, char **unix_name )
{
    data_size_t size = 1024;
    unsigned int ret;
    char *name;

    for (;;)
    {
        if (!(name = malloc( size + 1 ))) return STATUS_NO_MEMORY;

        SERVER_START_REQ( get_handle_unix_name )
        {
            req->handle = wine_server_obj_handle( handle );
            wine_server_set_reply( req, name, size );
            ret = wine_server_call( req );
            size = reply->name_len;
        }
        SERVER_END_REQ;

        if (!ret)
        {
            name[size] = 0;
            *unix_name = name;
            break;
        }
        free( name );
        if (ret != STATUS_BUFFER_OVERFLOW) break;
    }
    return ret;
}

static NTSTATUS server_get_name_info( HANDLE handle, FILE_NAME_INFORMATION *info, LONG *name_len )
{
    data_size_t size = 1024;
    NTSTATUS status;
    OBJECT_NAME_INFORMATION *name;

    for (;;)
    {
        if (!(name = malloc( size ))) return STATUS_NO_MEMORY;
        if (!(status = NtQueryObject( handle, ObjectNameInformation, name, size, &size )))
        {
            const WCHAR *ptr = name->Name.Buffer;
            const WCHAR *end = ptr + name->Name.Length / sizeof(WCHAR);

            /* Skip the volume mount point (if any). */
            while (ptr != end && *ptr == '\\') ++ptr;
            while (ptr != end && *ptr != '\\') ++ptr;
            while (ptr != end && *ptr == '\\') ++ptr;
            while (ptr != end && *ptr != '\\') ++ptr;

            info->FileNameLength = (end - ptr) * sizeof(WCHAR);
            if (*name_len < info->FileNameLength) status = STATUS_BUFFER_OVERFLOW;
            else *name_len = info->FileNameLength;
            if (info->FileNameLength) memcpy( info->FileName, ptr, *name_len );
            free( name );
        }
        else
        {
            free( name );
            if (status == STATUS_INFO_LENGTH_MISMATCH || status == STATUS_BUFFER_OVERFLOW) continue;
        }
        return status;
    }
}


#ifdef __APPLE__
static LONGLONG get_free_bytes_for_important_data(int fd)
{
    CFURLRef url = NULL;
    CFNumberRef num = NULL;
    char *path = NULL;
    LONGLONG space = -1;

    if (!(path = malloc( MAXPATHLEN ))) goto done;
    if (fcntl( fd, F_GETPATH, path ) == -1) goto done;
    if (!(url = CFURLCreateFromFileSystemRepresentation( NULL, (UInt8 *)path, strlen(path), false ))) goto done;
    if (!CFURLCopyResourcePropertyForKey( url, kCFURLVolumeAvailableCapacityForImportantUsageKey, &num, NULL )) goto done;
    CFNumberGetValue( num, kCFNumberLongLongType, &space );
    if (space == 0)
    {
        /* It's unlikely that a writeable disk has exactly 0 free bytes. This
         * probably means the disk is read-only, or is not APFS. Fall back to
         * statfs. */
        space = -1;
    }

done:
    free( path );
    if (url) CFRelease( url );
    if (num) CFRelease( num );
    return space;
}
#endif

static NTSTATUS get_full_size_info(int fd, FILE_FS_FULL_SIZE_INFORMATION *info) {
    struct stat st;
    ULONGLONG bsize;

#if !defined(linux) || !defined(HAVE_FSTATFS)
    struct statvfs stfs;
#else
    struct statfs stfs;
#endif

#ifdef __APPLE__
    LONGLONG important_free_bytes;
#endif

    if (fstat( fd, &st ) < 0) return errno_to_status( errno );
    if (!S_ISREG(st.st_mode) && !S_ISDIR(st.st_mode)) return STATUS_INVALID_DEVICE_REQUEST;

    /* Linux's fstatvfs is buggy */
#if !defined(linux) || !defined(HAVE_FSTATFS)
    if (fstatvfs( fd, &stfs ) < 0) return errno_to_status( errno );
    bsize = stfs.f_frsize;
#else
    if (fstatfs( fd, &stfs ) < 0) return errno_to_status( errno );
    bsize = stfs.f_bsize;
#endif

#ifdef __APPLE__
    important_free_bytes = get_free_bytes_for_important_data( fd );
    if (important_free_bytes != -1) stfs.f_bavail = stfs.f_bfree = important_free_bytes / bsize;
#endif

    if (bsize == 2048)  /* assume CD-ROM */
    {
        info->BytesPerSector = 2048;
        info->SectorsPerAllocationUnit = 1;
    }
    else
    {
        info->BytesPerSector = 512;
        info->SectorsPerAllocationUnit = 8;
    }
    info->TotalAllocationUnits.QuadPart = bsize * stfs.f_blocks / (info->BytesPerSector * info->SectorsPerAllocationUnit);
    info->CallerAvailableAllocationUnits.QuadPart = bsize * stfs.f_bavail / (info->BytesPerSector * info->SectorsPerAllocationUnit);
    info->ActualAvailableAllocationUnits.QuadPart = bsize * stfs.f_bfree / (info->BytesPerSector * info->SectorsPerAllocationUnit);
    return STATUS_SUCCESS;
}

static NTSTATUS get_full_size_info_ex(int fd, FILE_FS_FULL_SIZE_INFORMATION_EX *info)
{
    FILE_FS_FULL_SIZE_INFORMATION full_info;
    NTSTATUS status;

    if ((status = get_full_size_info(fd, &full_info)) != STATUS_SUCCESS)
        return status;

    info->ActualTotalAllocationUnits = full_info.TotalAllocationUnits.QuadPart;
    info->ActualAvailableAllocationUnits = full_info.ActualAvailableAllocationUnits.QuadPart;
    info->ActualPoolUnavailableAllocationUnits = 0;
    info->CallerAvailableAllocationUnits = full_info.CallerAvailableAllocationUnits.QuadPart;
    info->CallerPoolUnavailableAllocationUnits = 0;
    info->UsedAllocationUnits = info->ActualTotalAllocationUnits - info->ActualAvailableAllocationUnits;
    info->CallerTotalAllocationUnits = info->CallerAvailableAllocationUnits + info->UsedAllocationUnits;
    info->TotalReservedAllocationUnits = 0;
    info->VolumeStorageReserveAllocationUnits = 0;
    info->AvailableCommittedAllocationUnits = 0;
    info->PoolAvailableAllocationUnits = 0;
    info->SectorsPerAllocationUnit = full_info.SectorsPerAllocationUnit;
    info->BytesPerSector = full_info.BytesPerSector;

    return STATUS_SUCCESS;
}


static NTSTATUS server_get_file_info( HANDLE handle, IO_STATUS_BLOCK *io, void *buffer,
                                      ULONG length, FILE_INFORMATION_CLASS info_class )
{
    SERVER_START_REQ( get_file_info )
    {
        req->handle = wine_server_obj_handle( handle );
        req->info_class = info_class;
        wine_server_set_reply( req, buffer, length );
        io->Status = wine_server_call( req );
        io->Information = wine_server_reply_size( reply );
    }
    SERVER_END_REQ;
    if (io->Status == STATUS_NOT_IMPLEMENTED)
        FIXME( "Unsupported info class %x\n", info_class );
    return io->Status;

}


static unsigned int server_open_file_object( HANDLE *ret_handle, ACCESS_MASK access, OBJECT_ATTRIBUTES *attr,
                                             ULONG sharing, ULONG options );

static struct file_identity drive_c_root;  /* of this process's prefix, set when there is another one (get_drive_prefix) */
static void append_other_drive_c( struct dir_data *data, const UNICODE_STRING *mask, const char *prefix );


/* retrieve device/inode number for all the drives */
static unsigned int get_drives_info( struct file_identity info[MAX_DOS_DRIVES] )
{
    static pthread_mutex_t cache_mutex = PTHREAD_MUTEX_INITIALIZER;
    static struct file_identity cache[MAX_DOS_DRIVES];
    static time_t last_update;
    static unsigned int nb_drives;
    unsigned int ret;
    time_t now = time(NULL);

    mutex_lock( &cache_mutex );
    if (now != last_update)
    {
        char *buffer, *p;
        struct stat st;
        unsigned int i;

        if (asprintf( &buffer, "%s/dosdevices/a:", config_dir ) != -1)
        {
            char *other = NULL;
            size_t other_len = 0;

            /* an elevated program has the drives of the user's session as well (get_drive_prefix) */
            if (sysrun_user_name && asprintf( &other, "%s/dosdevices/a:", sysrun_other_prefix ) != -1) other_len = strlen(other) - 2;
            else other = NULL;
            p = buffer + strlen(buffer) - 2;

            for (i = nb_drives = 0; i < MAX_DOS_DRIVES; i++)
            {
                *p = 'a' + i;
                if (other) other[other_len] = 'a' + i;
                if (!stat( buffer, &st ) || (other && i != 2 && i != 25 && !stat( other, &st )))
                {
                    cache[i].dev = st.st_dev;
                    cache[i].ino = st.st_ino;
                    nb_drives++;
                }
                else
                {
                    cache[i].dev = 0;
                    cache[i].ino = 0;
                }
            }
            free( other );
            free( buffer );
        }
        last_update = now;
    }
    memcpy( info, cache, sizeof(cache) );
    ret = nb_drives;
    mutex_unlock( &cache_mutex );
    return ret;
}


/* Find a DOS device which can act as the root of "path".
 * Similar to find_drive_root(), but returns -1 instead of crossing volumes. */
static int find_dos_device( const char *path )
{
    int len = strlen(path);
    int drive;
    char *buffer;
    struct stat st;
    struct file_identity info[MAX_DOS_DRIVES];
    dev_t dev_id;

    if (!get_drives_info( info )) return -1;

    if (stat( path, &st ) < 0) return -1;
    dev_id = st.st_dev;

    /* strip off trailing slashes */
    while (len > 1 && path[len - 1] == '/') len--;

    /* make a copy of the path */
    if (!(buffer = malloc( len + 1 ))) return -1;
    memcpy( buffer, path, len );
    buffer[len] = 0;

    for (;;)
    {
        if (!stat( buffer, &st ) && S_ISDIR( st.st_mode ))
        {
            if (st.st_dev != dev_id) break;

            for (drive = 0; drive < MAX_DOS_DRIVES; drive++)
            {
                if ((info[drive].dev == st.st_dev) && (info[drive].ino == st.st_ino))
                {
                    TRACE( "%s -> drive %c:, root=%s, name=%s\n",
                           debugstr_a(path), 'A' + drive, debugstr_a(buffer), debugstr_a(path + len));
                    free( buffer );
                    return drive;
                }
            }
        }
        if (len <= 1) break;  /* reached root */
        while (len > 1 && path[len - 1] != '/') len--;
        while (len > 1 && path[len - 1] == '/') len--;
        buffer[len] = 0;
    }
    free( buffer );
    return -1;
}

static NTSTATUS get_mountmgr_fs_info( HANDLE handle, int fd, struct mountmgr_unix_drive *drive, ULONG size )
{
    OBJECT_ATTRIBUTES attr;
    UNICODE_STRING string;
    char *unix_name;
    HANDLE mountmgr;
    unsigned int status;
    int letter = -1;

    if (!server_get_unix_name( handle, &unix_name ))
    {
        letter = find_dos_device( unix_name );
        free( unix_name );
    }
    memset( drive, 0, sizeof(*drive) );
    if (letter == -1)
    {
        struct stat st;

        fstat( fd, &st );
        drive->unix_dev = st.st_rdev ? st.st_rdev : st.st_dev;
    }
    else
        drive->letter = 'a' + letter;

    init_unicode_string( &string, MOUNTMGR_DEVICE_NAME );
    InitializeObjectAttributes( &attr, &string, 0, NULL, NULL );
    status = server_open_file_object( &mountmgr, GENERIC_READ | SYNCHRONIZE, &attr,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_SYNCHRONOUS_IO_NONALERT );
    if (status) return status;

    status = sync_ioctl( mountmgr, IOCTL_MOUNTMGR_QUERY_UNIX_DRIVE, drive, sizeof(*drive), drive, size );
    NtClose( mountmgr );
    if (status == STATUS_BUFFER_OVERFLOW) status = STATUS_SUCCESS;
    else if (status) WARN("failed to retrieve filesystem type from mountmgr, status %#x\n", status);
    return status;
}


/***********************************************************************
 *           get_dir_data_entry
 *
 * Return a directory entry from the cached data.
 */
static NTSTATUS get_dir_data_entry( struct dir_data *dir_data, int root_fd, void *info_ptr, IO_STATUS_BLOCK *io,
                                    ULONG max_length, FILE_INFORMATION_CLASS class,
                                    union file_directory_info **last_info )
{
    const struct dir_data_names *names = &dir_data->names[dir_data->pos];
    union file_directory_info *info;
    struct stat st;
    ULONG name_len, start, dir_size, attributes, reparse_tag;

    /* Resolve this cached basename against the live directory handle. */
    if (get_file_info( root_fd, names->unix_name, &st, &attributes, &reparse_tag ) == -1)
    {
        TRACE( "file no longer exists %s\n", debugstr_a(names->unix_name) );
        return STATUS_SUCCESS;
    }
    if (is_ignored_file( &st ))
    {
        TRACE( "ignoring file %s\n", debugstr_a(names->unix_name) );
        return STATUS_SUCCESS;
    }
    start = dir_info_align( io->Information );
    dir_size = dir_info_size( class, 0 );
    if (start + dir_size > max_length) return STATUS_MORE_ENTRIES;

    max_length -= start + dir_size;
    name_len = wcslen( names->long_name ) * sizeof(WCHAR);
    /* if this is not the first entry, fail; the first entry is always returned (but truncated) */
    if (*last_info && name_len > max_length) return STATUS_MORE_ENTRIES;

    info = (union file_directory_info *)((char *)info_ptr + start);
    info->dir.NextEntryOffset = 0;
    info->dir.FileIndex = 0;  /* NTFS always has 0 here, so let's not bother with it */

    /* all the structures except FileNamesInformation start with a FileDirectoryInformation layout */
    if (class != FileNamesInformation)
    {
        if (st.st_dev != dir_data->id.dev) st.st_ino = 0;  /* ignore inode if on a different device */
        fill_file_info( &st, attributes, info, class );
    }

    switch (class)
    {
    case FileDirectoryInformation:
        info->dir.FileNameLength = name_len;
        break;

    case FileFullDirectoryInformation:
        /* non-Extd classes return the reparse tag in EaSize if there is one */
        info->full.EaSize = reparse_tag;
        info->full.FileNameLength = name_len;
        break;

    case FileIdFullDirectoryInformation:
        info->id_full.EaSize = reparse_tag;
        info->id_full.FileNameLength = name_len;
        break;

    case FileBothDirectoryInformation:
        info->both.EaSize = reparse_tag;
        info->both.ShortNameLength = wcslen( names->short_name ) * sizeof(WCHAR);
        memcpy( info->both.ShortName, names->short_name, info->both.ShortNameLength );
        info->both.FileNameLength = name_len;
        break;

    case FileIdBothDirectoryInformation:
        info->id_both.EaSize = reparse_tag;
        info->id_both.ShortNameLength = wcslen( names->short_name ) * sizeof(WCHAR);
        memcpy( info->id_both.ShortName, names->short_name, info->id_both.ShortNameLength );
        info->id_both.FileNameLength = name_len;
        break;

    case FileIdExtdBothDirectoryInformation:
        /* Extd classes do *not* return the reparse tag in EaSize */
        info->extd_both.EaSize = 0; /* FIXME */
        info->extd_both.ReparsePointTag = reparse_tag;
        info->extd_both.ShortNameLength = wcslen( names->short_name ) * sizeof(WCHAR);
        memcpy( info->extd_both.ShortName, names->short_name, info->extd_both.ShortNameLength );
        info->extd_both.FileNameLength = name_len;
        break;

    case FileIdGlobalTxDirectoryInformation:
        info->id_tx.TxInfoFlags = 0;
        memset( &info->id_tx.LockingTransactionId, 0, sizeof(GUID) );
        info->id_tx.FileNameLength = name_len;
        break;

    case FileNamesInformation:
        info->names.FileNameLength = name_len;
        break;

    default:
        assert(0);
        return 0;
    }

    memcpy( (char *)info + dir_size, names->long_name, min( name_len, max_length ) );
    io->Information = start + dir_size + min( name_len, max_length );
    if (*last_info) (*last_info)->next = (char *)info - (char *)*last_info;
    *last_info = info;
    return name_len > max_length ? STATUS_BUFFER_OVERFLOW : STATUS_SUCCESS;
}

#ifdef VFAT_IOCTL_READDIR_BOTH

/***********************************************************************
 *           read_directory_vfat
 *
 * Read a directory using the VFAT ioctl; helper for NtQueryDirectoryFile.
 */
static NTSTATUS read_directory_data_vfat( struct dir_data *data, int fd, const UNICODE_STRING *mask )
{
    char *short_name, *long_name;
    KERNEL_DIRENT de[2];
    NTSTATUS status = STATUS_NO_MEMORY;
    off_t old_pos = lseek( fd, 0, SEEK_CUR );

    lseek( fd, 0, SEEK_SET );

    if (ioctl( fd, VFAT_IOCTL_READDIR_BOTH, (long)de ) == -1)
    {
        if (errno != ENOENT)
        {
            status = STATUS_NOT_SUPPORTED;
            goto done;
        }
        de[0].d_reclen = 0;
    }

    if (!append_entry( data, ".", NULL, mask )) goto done;
    if (!append_entry( data, "..", NULL, mask )) goto done;

    while (de[0].d_reclen)
    {
        if (strcmp( de[0].d_name, "." ) && strcmp( de[0].d_name, ".." ))
        {
            if (de[1].d_name[0])
            {
                short_name = de[0].d_name;
                long_name = de[1].d_name;
            }
            else
            {
                long_name = de[0].d_name;
                short_name = NULL;
            }
            if (!append_entry( data, long_name, short_name, mask )) goto done;
        }
        if (ioctl( fd, VFAT_IOCTL_READDIR_BOTH, (long)de ) == -1) break;
    }
    status = STATUS_SUCCESS;
done:
    lseek( fd, old_pos, SEEK_SET );
    return status;
}
#endif /* VFAT_IOCTL_READDIR_BOTH */


#ifdef HAVE_GETATTRLIST
/***********************************************************************
 *           read_directory_getattrlist
 *
 * Read a single file from a directory by determining whether the file
 * identified by mask exists using getattrlist.
 */
static NTSTATUS read_directory_data_getattrlist( struct dir_data *data, const char *unix_name )
{
    struct attrlist attrlist;
#pragma pack(push,4)
    struct
    {
        u_int32_t length;
        struct attrreference name_reference;
        fsobj_type_t type;
        char name[NAME_MAX * 3 + 1];
    } buffer;
#pragma pack(pop)

    memset( &attrlist, 0, sizeof(attrlist) );
    attrlist.bitmapcount = ATTR_BIT_MAP_COUNT;
    attrlist.commonattr = ATTR_CMN_NAME | ATTR_CMN_OBJTYPE;
    if (getattrlist( unix_name, &attrlist, &buffer, sizeof(buffer), FSOPT_NOFOLLOW ) == -1)
        return STATUS_NO_SUCH_FILE;
    /* If unix_name named a symlink, the above may have succeeded even if the symlink is broken.
       Check that with another call without FSOPT_NOFOLLOW.  We don't ask for any attributes. */
    if (buffer.type == VLNK)
    {
        u_int32_t dummy;
        attrlist.commonattr = 0;
        if (getattrlist( unix_name, &attrlist, &dummy, sizeof(dummy), 0 ) == -1)
            return STATUS_NO_SUCH_FILE;
    }

    TRACE( "found %s\n", debugstr_a(buffer.name) );

    if (!append_entry( data, buffer.name, NULL, NULL )) return STATUS_NO_MEMORY;

    return STATUS_SUCCESS;
}
#endif  /* HAVE_GETATTRLIST */


/***********************************************************************
 *           read_directory_stat
 *
 * Read a single file from a directory by determining whether the file
 * identified by mask exists using stat.
 */
static NTSTATUS read_directory_data_stat( struct dir_data *data, int root_fd, const char *unix_name )
{
    struct stat st;

    /* if the file system is not case sensitive we can't find the actual name through stat() */
    /* Use the queried directory for both the casefold probe and exact lookup. */
    if (!get_dir_case_sensitivity( root_fd, "." )) return STATUS_NO_SUCH_FILE;
    if (fstatat( root_fd, unix_name, &st, 0 ) == -1) return STATUS_NO_SUCH_FILE;

    TRACE( "found %s\n", debugstr_a(unix_name) );

    if (!append_entry( data, unix_name, NULL, NULL )) return STATUS_NO_MEMORY;

    return STATUS_SUCCESS;
}


/***********************************************************************
 *           read_directory_readdir
 *
 * Read a directory using the POSIX readdir interface; helper for NtQueryDirectoryFile.
 */
static NTSTATUS read_directory_data_readdir( struct dir_data *data, int root_fd, const UNICODE_STRING *mask )
{
    struct dirent *de;
    NTSTATUS status = STATUS_NO_MEMORY;
    DIR *dir;
    int fd;

    /* Opening "." creates a fresh file description, unlike dup(). */
    if ((fd = openat( root_fd, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC )) == -1)
        return STATUS_NO_SUCH_FILE;
    if (!(dir = fdopendir( fd )))
    {
        close( fd );
        return STATUS_NO_SUCH_FILE;
    }

    if (!append_entry( data, ".", NULL, mask )) goto done;
    if (!append_entry( data, "..", NULL, mask )) goto done;
    while ((de = readdir( dir )))
    {
        if (!strcmp( de->d_name, "." ) || !strcmp( de->d_name, ".." )) continue;
        if (!append_entry( data, de->d_name, NULL, mask )) goto done;
    }
    status = STATUS_SUCCESS;

done:
    closedir( dir );
    return status;
}


/***********************************************************************
 *           read_directory_data
 *
 * Read the full contents of a directory, using one of the above helper functions.
 */
static NTSTATUS read_directory_data( struct dir_data *data, int fd, const UNICODE_STRING *mask )
{
    NTSTATUS status;
#ifdef __linux__
    const int root_fd = fd;       /* Linux never changes the working directory. */
#else
    const int root_fd = AT_FDCWD;
#endif

#ifdef VFAT_IOCTL_READDIR_BOTH
    if (!(status = read_directory_data_vfat( data, fd, mask ))) return status;
#endif

    if (!has_wildcard( mask ))
    {
        /* convert the mask to a Unix name and check for it */
        char unix_name[MAX_DIR_ENTRY_LEN * 3 + 1];
        int ret = ntdll_wcstoumbs( mask->Buffer, mask->Length / sizeof(WCHAR),
                                   unix_name, sizeof(unix_name) - 1, TRUE );
        if (ret > 0)
        {
            unix_name[ret] = 0;
#ifdef HAVE_GETATTRLIST
            if (!(status = read_directory_data_getattrlist( data, unix_name ))) return status;
#endif
            if (!(status = read_directory_data_stat( data, root_fd, unix_name ))) return status;
        }
    }

    return read_directory_data_readdir( data, root_fd, mask );
}


/* compare file names for directory sorting */
static int name_compare( const void *a, const void *b )
{
    const struct dir_data_names *file_a = (const struct dir_data_names *)a;
    const struct dir_data_names *file_b = (const struct dir_data_names *)b;
    int ret = wcsicmp( file_a->long_name, file_b->long_name );
    if (!ret) ret = wcscmp( file_a->long_name, file_b->long_name );
    return ret;
}


/***********************************************************************
 *           init_cached_dir_data
 *
 * Initialize the cached directory contents.
 */
static NTSTATUS init_cached_dir_data( struct dir_data **data_ret, int fd, const UNICODE_STRING *mask )
{
    struct dir_data *data;
    struct stat st;
    NTSTATUS status;
    unsigned int i;

    if (!(data = calloc( 1, sizeof(*data) ))) return STATUS_NO_MEMORY;

    if ((status = read_directory_data( data, fd, mask )))
    {
        free_dir_data( data );
        return status;
    }
    if (sysrun_other_prefix && (!data->count || has_wildcard( mask )) && !fstat( fd, &st ) && st.st_dev == drive_c_root.dev && st.st_ino == drive_c_root.ino)
    {
        append_other_drive_c( data, mask, sysrun_other_prefix );
        if (sysrun_shared_prefix && (!data->count || has_wildcard( mask ))) append_other_drive_c( data, mask, sysrun_shared_prefix );
    }

    if (mask)
    {
        data->mask.Length = data->mask.MaximumLength = mask->Length;
        if (!(data->mask.Buffer = malloc( mask->Length )))
        {
            free_dir_data( data );
            return STATUS_NO_MEMORY;
        }
        memcpy(data->mask.Buffer, mask->Buffer, mask->Length);
    }

    /* sort filenames, but not "." and ".." */
    i = 0;
    if (i < data->count && !strcmp( data->names[i].unix_name, "." )) i++;
    if (i < data->count && !strcmp( data->names[i].unix_name, ".." )) i++;
    if (i < data->count) qsort( data->names + i, data->count - i, sizeof(*data->names), name_compare );

    if (data->count)
    {
        /* A failed stat leaves the identity unset rather than reading garbage. */
        if (!fstat( fd, &st ))
        {
            data->id.dev = st.st_dev;
            data->id.ino = st.st_ino;
        }
    }

    TRACE( "mask %s found %u files\n", debugstr_us( mask ), data->count );
    for (i = 0; i < data->count; i++)
        TRACE( "%s %s\n", debugstr_w(data->names[i].long_name), debugstr_w(data->names[i].short_name) );

    *data_ret = data;
    return data->count ? STATUS_SUCCESS : STATUS_NO_SUCH_FILE;
}


/***********************************************************************
 *           ustring_equal
 *
 * Simplified version of RtlEqualUnicodeString that performs only case-sensitive comparisons.
 */
static BOOLEAN ustring_equal( const UNICODE_STRING *a, const UNICODE_STRING *b )
{
    USHORT length_a = (a ? a->Length : 0);
    USHORT length_b = (b ? b->Length : 0);

    if (length_a != length_b) return FALSE;
    if (length_a == 0) return TRUE;
    return !memcmp(a->Buffer, b->Buffer, a->Length);
}


static void release_dir_cache_entry( struct dir_cache_entry *entry )
{
    if (InterlockedDecrement( &entry->refs )) return;
    free_dir_data( entry->data );
    pthread_mutex_destroy( &entry->mutex );
    free( entry );
}

/* Process server replies and take a reference in request order. The server
 * may reassign a freed index on the very next request, even while another
 * thread is still using the old entry. Only the mapping is changed here. */
static NTSTATUS get_dir_cache_entry( HANDLE handle, struct dir_cache_entry **ret,
                                     struct dir_cache_entry **retired, unsigned int *retired_count )
{
    unsigned int i, entry = 0;
    int free_entries[16];
    unsigned int status;

    SERVER_START_REQ( get_directory_cache_entry )
    {
        req->handle = wine_server_obj_handle( handle );
        wine_server_set_reply( req, free_entries, sizeof(free_entries) );
        /* The request pipe can close even while SIGQUIT is masked. */
        if (!(status = server_call_with_cleanup( req ))) entry = reply->entry;

        for (i = 0; i < wine_server_reply_size( reply ) / sizeof(*free_entries); i++)
        {
            int free_idx = free_entries[i];
            if (free_idx < dir_data_cache_size && dir_data_cache[free_idx])
            {
                retired[(*retired_count)++] = dir_data_cache[free_idx];
                dir_data_cache[free_idx] = NULL;
            }
        }
    }
    SERVER_END_REQ;

    if (status) return status;

    if (entry >= dir_data_cache_size)
    {
        unsigned int size = max( dir_data_cache_initial_size, max( dir_data_cache_size * 2, entry + 1 ) );
        struct dir_cache_entry **new_cache = realloc( dir_data_cache, size * sizeof(*new_cache) );

        if (!new_cache) return STATUS_NO_MEMORY;
        memset( new_cache + dir_data_cache_size, 0, (size - dir_data_cache_size) * sizeof(*new_cache) );
        dir_data_cache = new_cache;
        dir_data_cache_size = size;
    }

    if (!dir_data_cache[entry])
    {
        struct dir_cache_entry *new_entry = calloc( 1, sizeof(*new_entry) );
        if (!new_entry) return STATUS_NO_MEMORY;
        if (pthread_mutex_init( &new_entry->mutex, NULL ))
        {
            free( new_entry );
            return STATUS_NO_MEMORY;
        }
        new_entry->refs = 1; /* the cache holds its own reference */
        dir_data_cache[entry] = new_entry;
    }

    *ret = dir_data_cache[entry];
    InterlockedIncrement( &(*ret)->refs );
    return STATUS_SUCCESS;
}

/* Keep close/duplicate-close from changing the handle between the fd lookup
 * and the slot request. No filesystem I/O or scan mutex under fd_cache_mutex. */
static NTSTATUS pin_directory( HANDLE handle, struct dir_cache_entry **entry, int *fd, int *needs_close )
{
    struct dir_cache_entry *retired[16];
    unsigned int retired_count = 0, i;
    enum server_fd_type type;
    NTSTATUS status;

    mutex_lock( &fd_cache_mutex ); /* the caller has already blocked server signals */
    status = server_get_unix_fd_locked( handle, FILE_LIST_DIRECTORY, fd, needs_close, &type );
    if (!status && type != FD_TYPE_DIR) status = STATUS_INVALID_PARAMETER;
    if (!status && !*needs_close)
    {
#ifdef F_DUPFD_CLOEXEC
        *fd = fcntl( *fd, F_DUPFD_CLOEXEC, 0 );
#else
        *fd = dup( *fd );
        if (*fd != -1) fcntl( *fd, F_SETFD, FD_CLOEXEC );
#endif
        if (*fd == -1) status = errno_to_status( errno );
        else *needs_close = 1;
    }
    if (!status) status = get_dir_cache_entry( handle, entry, retired, &retired_count );
    mutex_unlock( &fd_cache_mutex );

    for (i = 0; i < retired_count; i++) release_dir_cache_entry( retired[i] );
    if (status == STATUS_SHARING_VIOLATION) FIXME( "shared directory handle not supported yet\n" );
    return status;
}

/* The scan lock protects the contents and cursor, not just the slot pointer. */
static NTSTATUS get_cached_dir_data( HANDLE handle, struct dir_data **data, int fd,
                                     const UNICODE_STRING *mask, BOOLEAN restart_scan )
{
    NTSTATUS status = STATUS_SUCCESS;
    BOOLEAN fresh_handle = !*data;

    if (*data && restart_scan && mask && !ustring_equal( &(*data)->mask, mask ))
    {
        TRACE( "invalidating existing cache entry for handle %p, old mask: \"%s\", new mask: \"%s\"\n",
               handle, debugstr_us( &(*data)->mask ), debugstr_us( mask ));
        free_dir_data( *data );
        *data = NULL;
    }

    if (!*data)
    {
        status = init_cached_dir_data( data, fd, mask );
        if (status == STATUS_NO_SUCH_FILE && !fresh_handle) status = STATUS_NO_MORE_FILES;
    }

    if (restart_scan && *data) (*data)->pos = 0;
    return status;
}

/* Catch faults on caller memory so a bad buffer cannot strand the scan lock.
 * Snapshot the mask before passing it to the cache allocator or readdir. */
static NTSTATUS query_dir_data( HANDLE handle, struct dir_cache_entry *entry, int fd,
                                IO_STATUS_BLOCK *io, void *buffer, ULONG length,
                                FILE_INFORMATION_CLASS info_class, BOOLEAN single_entry,
                                const UNICODE_STRING *mask, BOOLEAN restart_scan,
                                NTSTATUS path_status, WCHAR **mask_buffer )
{
    NTSTATUS volatile status = path_status;
    struct dir_data *data;
    UNICODE_STRING mask_copy;
    const UNICODE_STRING *query_mask;
#ifdef __linux__
    const int root_fd = fd;
#else
    const int root_fd = AT_FDCWD;
#endif

    __TRY
    {
        io->Information = 0;
        query_mask = NULL;
        if (!status && mask)
        {
            mask_copy = *mask;
            if (mask_copy.Length)
            {
                if (!(*mask_buffer = malloc( mask_copy.Length ))) status = STATUS_NO_MEMORY;
                else
                {
                    memcpy( *mask_buffer, mask_copy.Buffer, mask_copy.Length );
                    mask_copy.Buffer = *mask_buffer;
                    query_mask = &mask_copy;
                }
            }
        }
        if (!status && !(status = get_cached_dir_data( handle, &entry->data, fd, query_mask, restart_scan )))
        {
            union file_directory_info *last_info = NULL;
            struct timespec start, now;

            data = entry->data;
            clock_gettime( CLOCK_MONOTONIC, &start );
            while (!status && data->pos < data->count)
            {
                status = get_dir_data_entry( data, root_fd, buffer, io, length, info_class, &last_info );
                if (!status || status == STATUS_BUFFER_OVERFLOW) data->pos++;
                if (single_entry && last_info) break;
                /* Signals stay blocked for the whole query, so a slow share would hold
                 * SuspendThread off until the buffer is full. After about 50 ms return
                 * the entries so far; callers continue until STATUS_NO_MORE_FILES.
                 * The vDSO clock makes no system call; the initial read stays unbounded. */
                if (last_info && !clock_gettime( CLOCK_MONOTONIC, &now ) &&
                    (now.tv_sec - start.tv_sec) * 1000000000LL + now.tv_nsec - start.tv_nsec >= 50000000)
                    break;
            }

            if (!last_info) status = STATUS_NO_MORE_FILES;
            else if (status == STATUS_MORE_ENTRIES) status = STATUS_SUCCESS;
        }
        if (status != STATUS_NO_SUCH_FILE) io->Status = status;
        TRACE( "=> %x (%ld)\n", status, io->Information );
    }
    __EXCEPT
    {
        /* This also covers the filesystem work above, so a fault in ntdll's own
         * code here is reported as a bad caller buffer; check +file traces first. */
        status = STATUS_ACCESS_VIOLATION;
    }
    __ENDTRY
    return status;
}


/******************************************************************************
 *              NtQueryDirectoryFile   (NTDLL.@)
 */
NTSTATUS WINAPI NtQueryDirectoryFile( HANDLE handle, HANDLE event, PIO_APC_ROUTINE apc_routine,
                                      void *apc_context, IO_STATUS_BLOCK *io, void *buffer, ULONG length,
                                      FILE_INFORMATION_CLASS info_class, BOOLEAN single_entry,
                                      UNICODE_STRING *mask, BOOLEAN restart_scan )
{
    /* Own the fd and cache entry until the query has finished. */
    struct dir_cache_entry *entry = NULL;
    int fd, needs_close;
    NTSTATUS status, path_status;
    WCHAR *mask_buffer = NULL;
    sigset_t sigset;
#ifdef __linux__
    BOOL in_dir;
#else
    int cwd;
#endif

    TRACE("(%p %p %p %p %p %p 0x%08x 0x%08x 0x%08x %s 0x%08x\n",
          handle, event, apc_routine, apc_context, io, buffer,
          length, info_class, single_entry, debugstr_us(mask),
          restart_scan);

    if (event || apc_routine)
    {
        FIXME( "Unsupported yet option\n" );
        return STATUS_NOT_IMPLEMENTED;
    }
    switch (info_class)
    {
    case FileDirectoryInformation:
    case FileBothDirectoryInformation:
    case FileFullDirectoryInformation:
    case FileIdBothDirectoryInformation:
    case FileIdExtdBothDirectoryInformation:
    case FileIdFullDirectoryInformation:
    case FileIdGlobalTxDirectoryInformation:
    case FileNamesInformation:
        if (length < dir_info_align( dir_info_size( info_class, 1 ))) return STATUS_INFO_LENGTH_MISMATCH;
        break;
    case FileObjectIdInformation:
        if (length != sizeof(FILE_OBJECTID_INFORMATION)) return STATUS_INFO_LENGTH_MISMATCH;
        return STATUS_INVALID_INFO_CLASS;
    case FileQuotaInformation:
        if (length != sizeof(FILE_QUOTA_INFORMATION)) return STATUS_INFO_LENGTH_MISMATCH;
        return STATUS_INVALID_INFO_CLASS;
    case FileReparsePointInformation:
        if (length != sizeof(FILE_REPARSE_POINT_INFORMATION)) return STATUS_INFO_LENGTH_MISMATCH;
        return STATUS_INVALID_INFO_CLASS;
    default:
        return STATUS_INVALID_INFO_CLASS;
    }
    if (!buffer) return STATUS_ACCESS_VIOLATION;

    /* SIGQUIT can end this thread without unwinding. Defer it until both the
     * descriptor and the scan reference (and any mutex) have been released. */
    pthread_sigmask( SIG_BLOCK, &server_block_set, &sigset );
    if (!(status = pin_directory( handle, &entry, &fd, &needs_close )))
    {
        mutex_lock( &entry->mutex );
#ifdef __linux__
        /* Preserve the search-permission check that fchdir used to make. */
        if ((in_dir = enter_query_dir( fd ))) path_status = STATUS_SUCCESS;
        else path_status = faccessat( fd, ".", X_OK, AT_EACCESS ) == -1 ? errno_to_status( errno ) : STATUS_SUCCESS;
#else
        mutex_lock( &dir_mutex );
        cwd = open( ".", O_RDONLY );
        path_status = fchdir( fd ) == -1 ? errno_to_status( errno ) : STATUS_SUCCESS;
#endif
        status = query_dir_data( handle, entry, fd, io, buffer, length, info_class,
                                 single_entry, mask, restart_scan, path_status, &mask_buffer );
#ifdef __linux__
        if (in_dir) leave_query_dir();
#else
        if (!path_status && (cwd == -1 || fchdir( cwd ) == -1)) chdir( "/" );
        mutex_unlock( &dir_mutex );
        if (cwd != -1) close( cwd );
#endif
        mutex_unlock( &entry->mutex );
        release_dir_cache_entry( entry );
        free( mask_buffer );
    }
    if (needs_close) close( fd );
    if (status == STATUS_THREAD_IS_TERMINATING) abort_thread( 0 );
    pthread_sigmask( SIG_SETMASK, &sigset, NULL );
    return status;
}


#if defined(HAVE_SYS_INOTIFY_H) && defined(__linux__)

/* The names in large folders that are searched again and again, for instance while thousands of files are copied into one: without them
 * each file would have the whole folder read, several times. inotify keeps them right. The kernel queues an event before the call that
 * made the change returns, whoever made it, so reading the queue first is enough. */

#define DIR_NAMES_MAX         16      /* folders */
#define DIR_NAMES_MIN_ENTRIES 128     /* smaller ones are read as fast */
#define DIR_NAMES_MIN_SCANS   16      /* a user has few inotify instances: most processes never need one */
#define DIR_NAMES_MAX_ENTRIES 200000

struct known_name
{
    struct known_name *next;
    unsigned int     len;        /* of the upper case name */
    WCHAR           *upper;
    char             name[1];    /* the upper case name comes after it */
};

struct dir_names
{
    dev_t             dev;
    ino_t             ino;
    int               scans;      /* times it was read; negative: not to be watched */
    int               wd;         /* 0: only the readings are counted */
    unsigned int      last_use;
    unsigned int      count, size;
    struct known_name **buckets;
};

static struct dir_names dir_names[DIR_NAMES_MAX];
static unsigned int dir_names_clock;
static int dir_names_inotify = -1;
static pthread_mutex_t dir_names_mutex = PTHREAD_MUTEX_INITIALIZER;

static struct known_name **get_dir_name_bucket( const struct dir_names *dir, const WCHAR *upper, unsigned int len )
{
    unsigned int hash = 0;

    while (len--) hash = hash * 31 + *upper++;
    return &dir->buckets[(hash ^ (hash >> 15)) & (dir->size - 1)];
}

static void free_dir_names( struct dir_names *dir )
{
    struct known_name *entry;
    unsigned int i;

    for (i = 0; i < dir->size; i++)
    {
        while ((entry = dir->buckets[i]))
        {
            dir->buckets[i] = entry->next;
            free( entry );
        }
    }
    free( dir->buckets );
    dir->buckets = NULL;
    dir->count = dir->size = 0;
}

static void forget_dir_names( struct dir_names *dir )
{
    if (dir->wd) inotify_rm_watch( dir_names_inotify, dir->wd );
    free_dir_names( dir );
    memset( dir, 0, sizeof(*dir) );
}

/* The newest goes last: of two names that differ only in case, the search takes the first that the folder has. */
static BOOL add_dir_name( struct dir_names *dir, const char *name )
{
    WCHAR upper[MAX_DIR_ENTRY_LEN];
    struct known_name *entry, **ptr;
    size_t size = offsetof( struct known_name, name ) + strlen( name ) + 1;
    int i, len = ntdll_umbstowcs( name, strlen(name), upper, MAX_DIR_ENTRY_LEN );

    if (len <= 0 || len > MAX_DIR_ENTRY_LEN) return TRUE;   /* no search finds it */
    for (i = 0; i < len; i++) upper[i] = ntdll_towupper( upper[i] );
    for (ptr = get_dir_name_bucket( dir, upper, len ); *ptr; ptr = &(*ptr)->next)
        if (!strcmp( (*ptr)->name, name )) return TRUE;
    if (dir->count >= DIR_NAMES_MAX_ENTRIES) return FALSE;
    size = (size + sizeof(WCHAR) - 1) & ~(sizeof(WCHAR) - 1);
    if (!(entry = malloc( size + len * sizeof(WCHAR) ))) return FALSE;
    entry->next = NULL;
    entry->len = len;
    entry->upper = (WCHAR *)((char *)entry + size);
    strcpy( entry->name, name );
    memcpy( entry->upper, upper, len * sizeof(WCHAR) );
    *ptr = entry;
    dir->count++;
    return TRUE;
}

static void remove_dir_name( struct dir_names *dir, const char *name )
{
    WCHAR upper[MAX_DIR_ENTRY_LEN];
    struct known_name *entry, **ptr;
    int i, len = ntdll_umbstowcs( name, strlen(name), upper, MAX_DIR_ENTRY_LEN );

    if (len <= 0 || len > MAX_DIR_ENTRY_LEN) return;
    for (i = 0; i < len; i++) upper[i] = ntdll_towupper( upper[i] );
    for (ptr = get_dir_name_bucket( dir, upper, len ); (entry = *ptr); ptr = &entry->next)
    {
        if (strcmp( entry->name, name )) continue;
        *ptr = entry->next;
        free( entry );
        dir->count--;
        return;
    }
}

/* What has changed since the last search. */
static void update_dir_names(void)
{
    char buffer[8192] __attribute__((aligned(8)));
    const struct inotify_event *event;
    ssize_t size;
    char *ptr;
    int i;

    while ((size = read( dir_names_inotify, buffer, sizeof(buffer) )) > 0)
    {
        for (ptr = buffer; ptr < buffer + size; ptr += sizeof(*event) + event->len)
        {
            event = (const struct inotify_event *)ptr;
            for (i = 0; i < DIR_NAMES_MAX; i++)
            {
                struct dir_names *dir = &dir_names[i];

                if (!dir->wd) continue;
                if (event->mask & IN_Q_OVERFLOW) forget_dir_names( dir );
                if (dir->wd != event->wd) continue;
                if (event->mask & IN_IGNORED)   /* the folder is gone, and the watch */
                {
                    dir->wd = 0;
                    forget_dir_names( dir );
                }
                else if (event->mask & (IN_CREATE | IN_MOVED_TO))
                {
                    if (!add_dir_name( dir, event->name )) forget_dir_names( dir );
                }
                else if (event->mask & (IN_DELETE | IN_MOVED_FROM)) remove_dir_name( dir, event->name );
                break;
            }
        }
    }
}

/* Others change these file systems only by way of this kernel, so that it knows of it. (What is under an overlay must not change while it is
 * mounted.) */
static BOOL is_watched_file_system( int fd )
{
    struct statfs st;

    if (fstatfs( fd, &st )) return FALSE;
    switch ((unsigned int)st.f_type)
    {
    case 0xef53:       /* ext4 */
    case 0x9123683e:   /* btrfs */
    case 0x58465342:   /* xfs */
    case 0xf2f52010:   /* f2fs */
    case 0x01021994:   /* tmpfs */
    case 0x794c7630:   /* overlayfs */
        return TRUE;
    }
    return FALSE;
}

/* Reads the names of a folder. It is watched first: a change in between is in both, which does no harm. */
static BOOL read_dir_names( struct dir_names *dir, int root_fd, const char *unix_name )
{
    struct known_name *entry, *list = NULL, **tail = &list;
    unsigned int count = 0;
    char path[32];
    struct dirent *de;
    struct stat st;
    BOOL ret = FALSE;
    DIR *stream;
    int fd;

    if (dir_names_inotify == -1 && (dir_names_inotify = inotify_init1( IN_NONBLOCK | IN_CLOEXEC )) == -1) return FALSE;
    if ((fd = openat( root_fd, unix_name, O_RDONLY | O_DIRECTORY | O_CLOEXEC )) == -1) return FALSE;
    if (fstat( fd, &st ) || st.st_dev != dir->dev || st.st_ino != dir->ino || !is_watched_file_system( fd ) ||
        !(stream = fdopendir( fd )))
    {
        close( fd );
        return FALSE;
    }
    snprintf( path, sizeof(path), "/proc/self/fd/%d", fd );
    if (!dir->wd)
    {
        int wd = inotify_add_watch( dir_names_inotify, path, IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_ONLYDIR );
        if (wd <= 0) goto done;
        dir->wd = wd;
    }
    free_dir_names( dir );
    while ((de = readdir( stream )))
    {
        if (++count > DIR_NAMES_MAX_ENTRIES) goto done;
        if (!(entry = malloc( offsetof( struct known_name, name ) + strlen( de->d_name ) + 1 ))) goto done;
        entry->next = NULL;
        strcpy( entry->name, de->d_name );
        *tail = entry;
        tail = &entry->next;
    }
    for (dir->size = 256; dir->size < 2 * count; dir->size *= 2) ;
    if (!(dir->buckets = calloc( dir->size, sizeof(*dir->buckets) )))
    {
        dir->size = 0;
        goto done;
    }
    for (entry = list; entry; entry = entry->next) if (!add_dir_name( dir, entry->name )) goto done;
    ret = TRUE;

done:
    while ((entry = list))
    {
        list = entry->next;
        free( entry );
    }
    closedir( stream );
    return ret;
}

/* Looks a name up without reading the folder; FALSE when its names are not at hand. */
static BOOL find_in_dir_names( int root_fd, const char *unix_name, const struct stat *st, const WCHAR *name, int length,
                               char *found, NTSTATUS *status )
{
    WCHAR upper[MAX_DIR_ENTRY_LEN];
    struct dir_names *dir = NULL;
    struct known_name *entry;
    sigset_t sigset;
    BOOL ret = FALSE;
    int i;

    if (length <= 0 || length > MAX_DIR_ENTRY_LEN) return FALSE;

    server_enter_uninterrupted_section( &dir_names_mutex, &sigset );
    if (dir_names_inotify != -1) update_dir_names();
    for (i = 0; i < DIR_NAMES_MAX; i++)
        if (dir_names[i].scans && dir_names[i].ino == st->st_ino && dir_names[i].dev == st->st_dev) dir = &dir_names[i];
    if (!dir || dir->scans < DIR_NAMES_MIN_SCANS) goto done;
    dir->last_use = ++dir_names_clock;
    if ((!dir->wd || dir->count > 2 * dir->size) && !read_dir_names( dir, root_fd, unix_name ))
    {
        dev_t dev = dir->dev;
        ino_t ino = dir->ino;

        forget_dir_names( dir );
        dir->dev = dev;
        dir->ino = ino;
        dir->scans = -1;
        dir->last_use = dir_names_clock;
        goto done;
    }

    for (i = 0; i < length; i++) upper[i] = ntdll_towupper( name[i] );
    for (entry = *get_dir_name_bucket( dir, upper, length ); entry; entry = entry->next)
        if (entry->len == length && !memcmp( entry->upper, upper, length * sizeof(WCHAR) )) break;
    if (entry) strcpy( found, entry->name );
    *status = entry ? STATUS_SUCCESS : STATUS_OBJECT_NAME_NOT_FOUND;
    ret = TRUE;

done:
    server_leave_uninterrupted_section( &dir_names_mutex, &sigset );
    return ret;
}

/* A folder was read for a name. */
static void count_dir_scan( const struct stat *st, unsigned int entries )
{
    struct dir_names *dir = &dir_names[0];
    sigset_t sigset;
    int i;

    if (entries < DIR_NAMES_MIN_ENTRIES) return;
    server_enter_uninterrupted_section( &dir_names_mutex, &sigset );
    for (i = 0; i < DIR_NAMES_MAX; i++)
    {
        if (dir_names[i].scans && dir_names[i].ino == st->st_ino && dir_names[i].dev == st->st_dev) break;
        if (dir_names[i].last_use < dir->last_use) dir = &dir_names[i];
    }
    if (i < DIR_NAMES_MAX) dir = &dir_names[i];
    else
    {
        forget_dir_names( dir );
        dir->dev = st->st_dev;
        dir->ino = st->st_ino;
    }
    dir->last_use = ++dir_names_clock;
    if (dir->scans >= 0) dir->scans++;
    server_leave_uninterrupted_section( &dir_names_mutex, &sigset );
}

#else

static BOOL find_in_dir_names( int root_fd, const char *unix_name, const struct stat *st, const WCHAR *name, int length,
                               char *found, NTSTATUS *status )
{
    return FALSE;
}

static void count_dir_scan( const struct stat *st, unsigned int entries )
{
}

#endif


/***********************************************************************
 *           find_file_in_dir
 *
 * Find a file in a directory the hard way, by doing a case-insensitive search.
 * The file found is appended to unix_name at pos.
 * There must be at least MAX_DIR_ENTRY_LEN+2 chars available at pos.
 */
static NTSTATUS find_file_in_dir( int root_fd, char *unix_name, int pos, const WCHAR *name, int length,
                                  BOOLEAN check_case )
{
    WCHAR buffer[MAX_DIR_ENTRY_LEN];
    BOOLEAN is_name_8_dot_3;
    DIR *dir;
    struct dirent *de;
    unsigned int entries = 0;
    NTSTATUS status;
    struct stat st;
    int fd, ret;

    /* try a shortcut for this directory */

    unix_name[pos++] = '/';
    ret = ntdll_wcstoumbs( name, length, unix_name + pos, MAX_DIR_ENTRY_LEN + 1, TRUE );
    if (ret >= 0 && ret <= MAX_DIR_ENTRY_LEN)
    {
        unix_name[pos + ret] = 0;
        if (!fstatat( root_fd, unix_name, &st, 0 )) return STATUS_SUCCESS;
    }
    if (check_case) goto not_found;  /* we want an exact match */

    if (pos > 1) unix_name[pos - 1] = 0;
    else unix_name[1] = 0;  /* keep the initial slash */

    /* check if it fits in 8.3 so that we don't look for short names if we won't need them */

    is_name_8_dot_3 = is_legal_8dot3_name( name, length );
#ifndef VFAT_IOCTL_READDIR_BOTH
    is_name_8_dot_3 = is_name_8_dot_3 && length >= 8 && name[4] == '~';
#endif

    /* only a name with a tilde there can be one that hash_short_file_name made */
    memset( &st, 0, sizeof(st) );
    if (!(length >= 8 && name[4] == '~') && !fstatat( root_fd, unix_name, &st, 0 ) &&
        find_in_dir_names( root_fd, unix_name, &st, name, length, unix_name + pos, &status ))
    {
        if (status) goto not_found;
        unix_name[pos - 1] = '/';
        return STATUS_SUCCESS;
    }

    if (!is_name_8_dot_3 && !get_dir_case_sensitivity( root_fd, unix_name )) goto not_found;

    /* now look for it through the directory */

#ifdef VFAT_IOCTL_READDIR_BOTH
    if (is_name_8_dot_3)
    {
        int fd = openat( root_fd, unix_name, O_RDONLY | O_DIRECTORY );
        if (fd != -1)
        {
            KERNEL_DIRENT kde[2];

            if (ioctl( fd, VFAT_IOCTL_READDIR_BOTH, (long)kde ) != -1)
            {
                unix_name[pos - 1] = '/';
                while (kde[0].d_reclen)
                {
                    if (kde[1].d_name[0])
                    {
                        ret = ntdll_umbstowcs( kde[1].d_name, strlen(kde[1].d_name),
                                               buffer, MAX_DIR_ENTRY_LEN );
                        if (ret == length && !wcsnicmp( buffer, name, ret ))
                        {
                            strcpy( unix_name + pos, kde[1].d_name );
                            close( fd );
                            return STATUS_SUCCESS;
                        }
                    }
                    ret = ntdll_umbstowcs( kde[0].d_name, strlen(kde[0].d_name),
                                           buffer, MAX_DIR_ENTRY_LEN );
                    if (ret == length && !wcsnicmp( buffer, name, ret ))
                    {
                        strcpy( unix_name + pos,
                                kde[1].d_name[0] ? kde[1].d_name : kde[0].d_name );
                        close( fd );
                        return STATUS_SUCCESS;
                    }
                    if (ioctl( fd, VFAT_IOCTL_READDIR_BOTH, (long)kde ) == -1)
                    {
                        close( fd );
                        goto not_found;
                    }
                }
                /* if that did not work, restore previous state of unix_name */
                unix_name[pos - 1] = 0;
            }
            close( fd );
        }
        /* fall through to normal handling */
    }
#endif /* VFAT_IOCTL_READDIR_BOTH */

    if ((fd = openat( root_fd, unix_name, O_RDONLY )) == -1) return errno_to_status( errno );
    if (!(dir = fdopendir( fd )))
    {
        close( fd );
        return errno_to_status( errno );
    }

    unix_name[pos - 1] = '/';
    while ((de = readdir( dir )))
    {
        entries++;
        ret = ntdll_umbstowcs( de->d_name, strlen(de->d_name), buffer, MAX_DIR_ENTRY_LEN );
        if (ret == length && !wcsnicmp( buffer, name, ret ))
        {
            strcpy( unix_name + pos, de->d_name );
            closedir( dir );
            if (st.st_ino) count_dir_scan( &st, entries );
            return STATUS_SUCCESS;
        }

        if (!is_name_8_dot_3) continue;

        if (!is_legal_8dot3_name( buffer, ret ))
        {
            WCHAR short_nameW[12];
            ret = hash_short_file_name( buffer, ret, short_nameW );
            if (ret == length && !wcsnicmp( short_nameW, name, length ))
            {
                strcpy( unix_name + pos, de->d_name );
                closedir( dir );
                return STATUS_SUCCESS;
            }
        }
    }
    closedir( dir );
    if (st.st_ino) count_dir_scan( &st, entries );

not_found:
    unix_name[pos - 1] = 0;
    return STATUS_OBJECT_NAME_NOT_FOUND;
}


#ifndef _WIN64

static const WCHAR catrootW[] = {'s','y','s','t','e','m','3','2','\\','c','a','t','r','o','o','t',0};
static const WCHAR catroot2W[] = {'s','y','s','t','e','m','3','2','\\','c','a','t','r','o','o','t','2',0};
static const WCHAR driversstoreW[] = {'s','y','s','t','e','m','3','2','\\','d','r','i','v','e','r','s','s','t','o','r','e',0};
static const WCHAR driversetcW[] = {'s','y','s','t','e','m','3','2','\\','d','r','i','v','e','r','s','\\','e','t','c',0};
static const WCHAR logfilesW[] = {'s','y','s','t','e','m','3','2','\\','l','o','g','f','i','l','e','s',0};
static const WCHAR spoolW[] = {'s','y','s','t','e','m','3','2','\\','s','p','o','o','l',0};
static const WCHAR system32W[] = {'s','y','s','t','e','m','3','2',0};
static const WCHAR sysnativeW[] = {'s','y','s','n','a','t','i','v','e',0};
static const WCHAR regeditW[] = {'r','e','g','e','d','i','t','.','e','x','e',0};
static const WCHAR windirW[] = {'\\','?','?','\\','C',':','\\','w','i','n','d','o','w','s','\\',0};
#ifdef __arm__
static const WCHAR syswow64W[] = {'s','y','s','a','r','m','3','2',0};
static const WCHAR syswow64_regeditW[] = {'s','y','s','a','r','m','3','2','\\','r','e','g','e','d','i','t','.','e','x','e',0};
static const WCHAR syswow64dirW[] = {'\\','?','?','\\','C',':','\\','w','i','n','d','o','w','s','\\','s','y','s','a','r','m','3','2','\\'};
#else
static const WCHAR syswow64W[] = {'s','y','s','w','o','w','6','4',0};
static const WCHAR syswow64_regeditW[] = {'s','y','s','w','o','w','6','4','\\','r','e','g','e','d','i','t','.','e','x','e',0};
static const WCHAR syswow64dirW[] = {'\\','?','?','\\','C',':','\\','w','i','n','d','o','w','s','\\','s','y','s','w','o','w','6','4','\\'};
#endif

static const WCHAR * const no_redirect[] =
{
    catrootW,
    catroot2W,
    driversstoreW,
    driversetcW,
    logfilesW,
    spoolW
};

static struct file_identity windir, sysdir;

static inline ULONG starts_with_path( const WCHAR *name, ULONG name_len, const WCHAR *prefix )
{
    ULONG len = wcslen( prefix );

    if (name_len < len) return 0;
    if (wcsnicmp( name, prefix, len )) return 0;
    if (name_len > len && name[len] != '\\') return 0;
    return len;
}

static BOOL replace_path( OBJECT_ATTRIBUTES *attr, UNICODE_STRING *str, ULONG prefix_len,
                          const WCHAR *match, const WCHAR *replace )
{
    const WCHAR *name = attr->ObjectName->Buffer;
    ULONG match_len, replace_len, len = attr->ObjectName->Length / sizeof(WCHAR);
    WCHAR *p;

    if (!starts_with_path( name + prefix_len, len - prefix_len, match )) return FALSE;

    match_len = wcslen( match );
    replace_len = wcslen( replace );
    str->Length = (len + replace_len - match_len) * sizeof(WCHAR);
    str->MaximumLength = str->Length + sizeof(WCHAR);
    if (!(p = str->Buffer = malloc( str->MaximumLength ))) return FALSE;

    memcpy( p, name, prefix_len * sizeof(WCHAR) );
    p += prefix_len;
    memcpy( p, replace, replace_len * sizeof(WCHAR) );
    p += replace_len;
    name += prefix_len + match_len;
    len -= prefix_len + match_len;
    memcpy( p, name, len * sizeof(WCHAR) );
    p[len] = 0;
    attr->ObjectName = str;
    return TRUE;
}

/***********************************************************************
 *           init_redirects
 */
static void init_redirects(void)
{
    static const char system_dir[] = "/dosdevices/c:/windows/system32";
    char *dir;
    struct stat st;

    if (asprintf( &dir, "%s%s", config_dir, system_dir ) == -1) return;
    if (!stat( dir, &st ))
    {
        sysdir.dev = st.st_dev;
        sysdir.ino = st.st_ino;
    }
    *strrchr( dir, '/' ) = 0;
    if (!stat( dir, &st ))
    {
        windir.dev = st.st_dev;
        windir.ino = st.st_ino;
    }
    else ERR( "%s: %s\n", dir, strerror(errno) );
    free( dir );

}

/***********************************************************************
 *           get_redirect
 */
static void get_redirect( OBJECT_ATTRIBUTES *attr, UNICODE_STRING *redir )
{
    const WCHAR *name = attr->ObjectName->Buffer;
    unsigned int i, prefix_len = 0, len = attr->ObjectName->Length / sizeof(WCHAR);
    struct thread_data *data = get_thread_data();
    BOOL disabled;

    if (!is_old_wow64()) return;

    disabled = data->teb ? get_teb64( data->teb )->TlsSlots[WOW64_TLS_FILESYSREDIR] : data->filesys_redir;

    if (!attr->RootDirectory)
    {
        prefix_len = wcslen( windirW );
        if (len < prefix_len || wcsnicmp( name, windirW, prefix_len )) return;
    }
    else
    {
        int fd, needs_close;
        struct stat st;

        if (!len) return;
        if (server_get_unix_fd( attr->RootDirectory, 0, &fd, &needs_close, NULL, NULL )) return;
        fstat( fd, &st );
        if (needs_close) close( fd );
        if (!is_same_file( &windir, &st ))
        {
            if (!is_same_file( &sysdir, &st )) return;
            if (disabled) return;
            if (name[0] == '\\') return;

            /* only check for paths that should NOT be redirected */
            for (i = 0; i < ARRAY_SIZE( no_redirect ); i++)
                if (starts_with_path( name, len, no_redirect[i] + 9 /* "system32\\" */)) return;

            /* redirect everything else */
            redir->Length = sizeof(syswow64dirW) + len * sizeof(WCHAR);
            redir->MaximumLength = redir->Length + sizeof(WCHAR);
            if (!(redir->Buffer = malloc( redir->MaximumLength ))) return;
            memcpy( redir->Buffer, syswow64dirW, sizeof(syswow64dirW) );
            memcpy( redir->Buffer + ARRAY_SIZE(syswow64dirW), name, len * sizeof(WCHAR) );
            redir->Buffer[redir->Length / sizeof(WCHAR)] = 0;
            attr->RootDirectory = 0;
            attr->ObjectName = redir;
            return;
        }
    }

    /* sysnative is redirected even when redirection is disabled */

    if (replace_path( attr, redir, prefix_len, sysnativeW, system32W )) return;
    if (disabled) return;

    for (i = 0; i < ARRAY_SIZE( no_redirect ); i++)
        if (starts_with_path( name + prefix_len, len - prefix_len, no_redirect[i] )) return;

    if (replace_path( attr, redir, prefix_len, system32W, syswow64W )) return;
    if (replace_path( attr, redir, prefix_len, regeditW, syswow64_regeditW )) return;
}

#endif


#define IS_OPTION_TRUE(ch) ((ch) == 'y' || (ch) == 'Y' || (ch) == 't' || (ch) == 'T' || (ch) == '1')

/***********************************************************************
 *           init_files
 */
void init_files(void)
{
    HANDLE key;
    char *root;
    struct stat st;

#ifndef _WIN64
    if (is_old_wow64()) init_redirects();
#endif
    sysrun_init_other_prefix();
    if (sysrun_other_prefix && asprintf( &root, "%s/dosdevices/c:/", config_dir ) != -1)
    {
        if (!stat( root, &st ))
        {
            drive_c_root.dev = st.st_dev;
            drive_c_root.ino = st.st_ino;
        }
        free( root );
    }
    /* a couple of directories that we don't want to return in directory searches */
    ignore_file( config_dir );
    ignore_file( "/dev" );
    ignore_file( "/proc" );
#ifdef linux
    ignore_file( "/sys" );
#endif
    /* retrieve initial umask */
    start_umask = umask( 0777 );
    umask( start_umask );

    if (!open_hkcu_key( "Software\\Wine", &key ))
    {
        static WCHAR showdotfilesW[] = {'S','h','o','w','D','o','t','F','i','l','e','s',0};
        char tmp[80];
        DWORD dummy;
        UNICODE_STRING nameW;

        init_unicode_string( &nameW, showdotfilesW );
        if (!NtQueryValueKey( key, &nameW, KeyValuePartialInformation, tmp, sizeof(tmp), &dummy ))
        {
            WCHAR *str = (WCHAR *)((KEY_VALUE_PARTIAL_INFORMATION *)tmp)->Data;
            show_dot_files = IS_OPTION_TRUE( str[0] );
        }
        NtClose( key );
    }
}


/******************************************************************************
 *           get_dos_device
 *
 * Get the Unix path of a DOS device.
 */
static NTSTATUS get_dos_device( char **unix_name, int start_pos )
{
    struct stat st;
    char *dev = *unix_name + start_pos;

    /* special case for drive devices */
    if (dev[0] && dev[1] == ':' && !dev[2]) return STATUS_BAD_DEVICE_TYPE;

    if (strchr( dev, '/' )) goto failed;

    for (;;)
    {
        if (!stat( *unix_name, &st ))
        {
            TRACE( "-> %s\n", debugstr_a(*unix_name));
            return STATUS_SUCCESS;
        }
        if (!dev) break;

        /* now try some defaults for it */
        if (!strcmp( dev, "aux" ))
        {
            strcpy( dev, "com1" );
            continue;
        }
        if (!strcmp( dev, "prn" ))
        {
            strcpy( dev, "lpt1" );
            continue;
        }
        break;
    }
failed:
    free( *unix_name );
    *unix_name = NULL;
    return STATUS_BAD_DEVICE_TYPE;
}


/* return the length of the DOS namespace prefix if any */
static inline int get_dos_prefix_len( const UNICODE_STRING *name )
{
    static const WCHAR dosdev_prefixW[] = {'\\','D','o','s','D','e','v','i','c','e','s','\\'};

    if (name->Length >= sizeof(nt_prefixW) &&
        !memcmp( name->Buffer, nt_prefixW, sizeof(nt_prefixW) ))
        return ARRAY_SIZE( nt_prefixW );

    if (name->Length >= sizeof(dosdev_prefixW) &&
        !wcsnicmp( name->Buffer, dosdev_prefixW, ARRAY_SIZE( dosdev_prefixW )))
        return ARRAY_SIZE( dosdev_prefixW );

    return 0;
}


/***********************************************************************
 *           remove_last_component
 *
 * Remove the last component of the path. Helper for find_drive_rootA.
 */
static unsigned int remove_last_component( const char *path, unsigned int len )
{
    int level = 0;

    while (level < 1)
    {
        /* find start of the last path component */
        unsigned int prev = len;
        if (prev <= 1) break;  /* reached root */
        while (prev > 1 && path[prev - 1] != '/') prev--;
        /* does removing it take us up a level? */
        if (len - prev != 1 || path[prev] != '.')  /* not '.' */
        {
            if (len - prev == 2 && path[prev] == '.' && path[prev+1] == '.')  /* is it '..'? */
                level--;
            else
                level++;
        }
        /* strip off trailing slashes */
        while (prev > 1 && path[prev - 1] == '/') prev--;
        len = prev;
    }
    return len;
}


/******************************************************************************
 *           find_file_id
 *
 * Recursively search directories from the dir queue for a given inode.
 */
static NTSTATUS find_file_id( int root_fd, char **unix_name, ULONG *len, ULONGLONG file_id, dev_t dev, struct list *dir_queue )
{
    unsigned int pos;
    int dir_fd;
    DIR *dir;
    struct dirent *de;
    NTSTATUS status;
    struct stat st;
    char *name = *unix_name;

    while (!(status = next_dir_in_queue( dir_queue, name )))
    {
        if ((dir_fd = openat( root_fd, name, O_RDONLY )) == -1) continue;
        if (!(dir = fdopendir( dir_fd )))
        {
            close( dir_fd );
            continue;
        }
        TRACE( "searching %s for %s\n", debugstr_a(name), wine_dbgstr_longlong(file_id) );
        pos = strlen( name );
        if (pos + MAX_DIR_ENTRY_LEN >= *len / sizeof(WCHAR))
        {
            if (!(name = realloc( name, *len * 2 )))
            {
                closedir( dir );
                return STATUS_NO_MEMORY;
            }
            *len *= 2;
            *unix_name = name;
        }
        name[pos++] = '/';
        while ((de = readdir( dir )))
        {
            if (!strcmp( de->d_name, "." ) || !strcmp( de->d_name, ".." )) continue;
            strcpy( name + pos, de->d_name );
            if (fstatat( root_fd, name, &st, AT_SYMLINK_NOFOLLOW ) == -1) continue;
            if (st.st_dev != dev) continue;
            if (st.st_ino == file_id)
            {
                closedir( dir );
                return STATUS_SUCCESS;
            }
            if (!S_ISDIR( st.st_mode )) continue;
            if ((status = add_dir_to_queue( dir_queue, name )) != STATUS_SUCCESS)
            {
                closedir( dir );
                return status;
            }
        }
        closedir( dir );
    }
    return status;
}


/******************************************************************************
 *           file_id_to_unix_file_name
 *
 * Lookup a file from its file id instead of its name.
 */
static NTSTATUS file_id_to_unix_file_name( const OBJECT_ATTRIBUTES *attr, char **unix_name_ret,
                                           UNICODE_STRING *nt_name )
{
    enum server_fd_type type;
    int root_fd, needs_close;
    char *unix_name;
    ULONG len;
    NTSTATUS status;
    ULONGLONG file_id;
    struct stat st, root_st;
    struct list dir_queue = LIST_INIT( dir_queue );

    nt_name->Buffer = NULL;
    if (attr->ObjectName->Length != sizeof(ULONGLONG)) return STATUS_OBJECT_PATH_SYNTAX_BAD;
    if (!attr->RootDirectory) return STATUS_INVALID_PARAMETER;
    memcpy( &file_id, attr->ObjectName->Buffer, sizeof(file_id) );

    len = 2 * MAX_DIR_ENTRY_LEN + 4;
    if (!(unix_name = malloc( len ))) return STATUS_NO_MEMORY;
    strcpy( unix_name, "." );

    if ((status = server_get_unix_fd( attr->RootDirectory, 0, &root_fd, &needs_close, &type, NULL )))
        goto done;

    if (type != FD_TYPE_DIR)
    {
        status = STATUS_OBJECT_TYPE_MISMATCH;
        goto done;
    }

    fstat( root_fd, &root_st );
    if (root_st.st_ino == file_id)  /* shortcut for "." */
    {
        status = STATUS_SUCCESS;
        goto done;
    }

    /* shortcut for ".." */
    if (!fstatat( root_fd, "..", &st, 0 ) && st.st_dev == root_st.st_dev && st.st_ino == file_id)
    {
        strcpy( unix_name, ".." );
        status = STATUS_SUCCESS;
    }
    else
    {
        status = add_dir_to_queue( &dir_queue, "." );
        if (!status)
            status = find_file_id( root_fd, &unix_name, &len, file_id, root_st.st_dev, &dir_queue );
        if (!status)  /* get rid of "./" prefix */
            memmove( unix_name, unix_name + 2, strlen(unix_name) - 1 );
        flush_dir_queue( &dir_queue );
    }

done:
    if (status == STATUS_SUCCESS)
    {
        TRACE( "%s -> %s\n", wine_dbgstr_longlong(file_id), debugstr_a(unix_name) );
        *unix_name_ret = unix_name;

        nt_name->MaximumLength = (strlen(unix_name) + 1) * sizeof(WCHAR);
        if ((nt_name->Buffer = malloc( nt_name->MaximumLength )))
        {
            DWORD i, len = ntdll_umbstowcs( unix_name, strlen(unix_name), nt_name->Buffer, strlen(unix_name) );
            nt_name->Buffer[len] = 0;
            nt_name->Length = len * sizeof(WCHAR);
            for (i = 0; i < len; i++) if (nt_name->Buffer[i] == '/') nt_name->Buffer[i] = '\\';
        }
    }
    else
    {
        TRACE( "%s not found in dir %p\n", wine_dbgstr_longlong(file_id), attr->RootDirectory );
        free( unix_name );
    }
    if (needs_close) close( root_fd );
    return status;
}


static NTSTATUS resolve_reparse_point( int fd, int root_fd, OBJECT_ATTRIBUTES *attr,
        UNICODE_STRING *nt_name, unsigned int nt_pos, unsigned int reparse_len, char **unix_name,
        int unix_len, int pos, UINT disposition, BOOL open_reparse, BOOL is_unix, unsigned int reparse_count );


/******************************************************************************
 *           lookup_unix_name
 *
 * Helper for nt_to_unix_file_name
 */
static NTSTATUS lookup_unix_name( int root_fd, OBJECT_ATTRIBUTES *attr, UNICODE_STRING *nt_name,
                                  unsigned int nt_pos, char **buffer, int unix_len, int pos,
                                  UINT disposition, BOOL open_reparse, BOOL is_unix, unsigned int reparse_count )
{
    static const WCHAR invalid_charsW[] = { INVALID_NT_CHARS, '/', 0 };
    const WCHAR *name = attr->ObjectName->Buffer + nt_pos;
    unsigned int name_len = (attr->ObjectName->Length / sizeof(WCHAR)) - nt_pos;
    NTSTATUS status;
    int ret;
    struct stat st;
    char *unix_name = *buffer;
    const WCHAR *ptr, *end;

    /* check syntax of individual components */

    for (ptr = name, end = name + name_len; ptr < end; ptr++)
    {
        if (*ptr == '\\') return STATUS_OBJECT_NAME_INVALID;  /* duplicate backslash */
        if (*ptr == '.')
        {
            if (ptr + 1 == end) return STATUS_OBJECT_NAME_INVALID;  /* "." element */
            if (ptr[1] == '\\') return STATUS_OBJECT_NAME_INVALID;  /* "." element */
            if (ptr[1] == '.')
            {
                if (ptr + 2 == end) return STATUS_OBJECT_NAME_INVALID;  /* ".." element */
                if (ptr[2] == '\\') return STATUS_OBJECT_NAME_INVALID;  /* ".." element */
            }
        }
        /* check for invalid characters (all chars except 0 are valid for unix) */
        for ( ; ptr < end && *ptr != '\\'; ptr++)
        {
            if (!*ptr) return STATUS_OBJECT_NAME_INVALID;
            if (is_unix) continue;
            if (*ptr < 32 || wcschr( invalid_charsW, *ptr )) return STATUS_OBJECT_NAME_INVALID;
        }
    }

    /* try a shortcut first */

    unix_name[pos] = '/';
    ret = ntdll_wcstoumbs( name, name_len, unix_name + pos + 1, unix_len - pos - 1, TRUE );
    if (ret >= 0 && ret < unix_len - pos - 1)
    {
        char *p;
        unix_name[pos + 1 + ret] = 0;
        for (p = unix_name + pos ; *p; p++) if (*p == '\\') *p = '/';
        if (!fstatat( root_fd, unix_name, &st, 0 ))
        {
            if (disposition == FILE_CREATE) return STATUS_OBJECT_NAME_COLLISION;
            return STATUS_SUCCESS;
        }
    }

    if (!name_len)  /* empty name -> drive root doesn't exist */
        return STATUS_OBJECT_PATH_NOT_FOUND;
    if (is_unix && (disposition == FILE_OPEN || disposition == FILE_OVERWRITE))
        return STATUS_OBJECT_NAME_NOT_FOUND;

    /* now do it component by component */

    while (name_len)
    {
        const WCHAR *end, *next;
        WCHAR *reparse_name;

        end = name;
        while (end < name + name_len && *end != '\\') end++;
        next = end;
        if (next < name + name_len) next++;
        name_len -= next - name;

        /* grow the buffer if needed */

        if (unix_len - pos < MAX_DIR_ENTRY_LEN + 3)
        {
            char *new_name;
            unix_len += 2 * MAX_DIR_ENTRY_LEN;
            if (!(new_name = realloc( unix_name, unix_len ))) return STATUS_NO_MEMORY;
            unix_name = *buffer = new_name;
        }

        status = find_file_in_dir( root_fd, unix_name, pos, name, end - name, is_unix );

        /* try to resolve it as a reparse point */
        if (status == STATUS_OBJECT_NAME_NOT_FOUND && (reparse_name = malloc( (end - name + 1) * sizeof(WCHAR) )))
        {
            int reparse_fd;

            memcpy( reparse_name, name, (end - name) * sizeof(WCHAR) );
            reparse_name[end - name] = '?';

            if (!name_len && open_reparse)
            {
                status = find_file_in_dir( root_fd, unix_name, pos, reparse_name, end - name + 1, is_unix );
            }
            else
            {
                if (!find_file_in_dir( root_fd, unix_name, pos, reparse_name, end - name + 1, is_unix )
                    && (reparse_fd = openat( root_fd, unix_name, O_RDONLY )) >= 0)
                {
                    status = resolve_reparse_point( reparse_fd, root_fd, attr, nt_name, nt_pos, next - name, buffer,
                                                    unix_len, pos, disposition, open_reparse, is_unix, reparse_count );
                    close( reparse_fd );
                    free( reparse_name );
                    return status;
                }
            }
            free( reparse_name );
        }

        /* if this is the last element, not finding it is not necessarily fatal */
        if (!name_len)
        {
            if (status == STATUS_OBJECT_NAME_NOT_FOUND)
            {
                if (disposition != FILE_OPEN && disposition != FILE_OVERWRITE)
                {
                    ret = ntdll_wcstoumbs( name, end - name, unix_name + pos + 1, MAX_DIR_ENTRY_LEN + 1, TRUE );
                    if (ret > 0 && ret <= MAX_DIR_ENTRY_LEN)
                    {
                        unix_name[pos] = '/';
                        pos += ret + 1;
                        if (end < next) unix_name[pos++] = '/';
                        unix_name[pos] = 0;
                        status = STATUS_NO_SUCH_FILE;
                        break;
                    }
                }
            }
            else if (status == STATUS_SUCCESS && disposition == FILE_CREATE)
            {
                status = STATUS_OBJECT_NAME_COLLISION;
            }
            if (end < next) strcat( unix_name, "/" );
        }
        else if (status == STATUS_OBJECT_NAME_NOT_FOUND) status = STATUS_OBJECT_PATH_NOT_FOUND;

        if (status != STATUS_SUCCESS) break;

        pos += strlen( unix_name + pos );
        nt_pos += next - name;
        name = next;
    }

    return status;
}


/* compares a part of a path with a name in ASCII, or in the Unix character set, without case; it can be the short name */
static BOOL is_path_element( const WCHAR *name, int len, const char *str )
{
    WCHAR buffer[MAX_DIR_ENTRY_LEN + 1], short_name[13];
    int size = ntdll_umbstowcs( str, strlen(str), buffer, ARRAY_SIZE(buffer) );

    if (size == len && !wcsnicmp( name, buffer, len )) return TRUE;
    return len > 4 && len <= 12 && name[4] == '~' &&
           hash_short_file_name( buffer, size, short_name ) == len && !wcsnicmp( name, short_name, len );
}

/* is there such a name in the root of drive C of a prefix? A link is no folder: an elevated program would look at what it leads to with
 * the system group (get_file_info), and the user can make one that leads anywhere */
static BOOL is_in_drive_c( const char *prefix, const WCHAR *name, int len, BOOL dir_only )
{
    struct stat st;
    BOOL ret = FALSE;
    char *path;
    int pos;

    if (!(path = malloc( strlen(prefix) + sizeof("/dosdevices/c:") + 2 * MAX_DIR_ENTRY_LEN + 3 ))) return FALSE;
    pos = sprintf( path, "%s/dosdevices/c:", prefix );
    if (!find_file_in_dir( AT_FDCWD, path, pos, name, len, FALSE )) ret = !dir_only || (!lstat( path, &st ) && S_ISDIR( st.st_mode ));
    free( path );
    return ret;
}

/******************************************************************************
 *           get_drive_prefix
 *
 * The prefix in which a name on a drive is looked for (sysrun_init_other_prefix). "name" is what follows the drive, without the backslash.
 *
 * - C:\users\NAME is the user's own folder for the elevated programs as well.
 * - A folder in the root of C: that is not in this process's prefix but in the other one, or in the one that all users share, is taken from
 *   there. Folders only: a file that a
 *   user puts there (C:\Program.exe) must not be found by an elevated program that is started with an unquoted path.
 * - The drives of the session (sticks, second disks) are in the user's prefix. A letter that the machine has comes first.
 */
static const char *get_drive_prefix( WCHAR drive, const WCHAR *name, int name_len )
{
    static const char * const machine_dirs[] = { "windows", "Program Files", "Program Files (x86)", "ProgramData", "users" };
    struct stat st;
    unsigned int i;
    char *path;
    int len, next;
    BOOL found;

    if (!sysrun_other_prefix || drive == 'z') return config_dir;

    if (drive != 'c')
    {
        /* the same order as in get_drives_info() */
        if (!sysrun_user_name || asprintf( &path, "%s/dosdevices/%c:", config_dir, (char)drive ) < 0) return config_dir;
        found = !stat( path, &st );
        free( path );
        if (found || asprintf( &path, "%s/dosdevices/%c:", sysrun_other_prefix, (char)drive ) < 0) return config_dir;
        found = !stat( path, &st );
        free( path );
        return found ? sysrun_other_prefix : config_dir;
    }

    for (len = 0; len < name_len && name[len] != '\\'; len++) /* nothing */;
    if (!len || len > MAX_DIR_ENTRY_LEN) return config_dir;
    for (i = 0; i < ARRAY_SIZE(machine_dirs); i++)
    {
        if (!is_path_element( name, len, machine_dirs[i] )) continue;
        if (!sysrun_user_name || i != ARRAY_SIZE(machine_dirs) - 1 || len == name_len) return config_dir;
        name += len + 1;
        name_len -= len + 1;
        for (next = 0; next < name_len && name[next] != '\\'; next++) /* nothing */;
        return is_path_element( name, next, sysrun_user_name ) ? sysrun_other_prefix : config_dir;
    }
    if (is_in_drive_c( config_dir, name, len, FALSE )) return config_dir;
    if (is_in_drive_c( sysrun_other_prefix, name, len, TRUE )) return sysrun_other_prefix;
    if (sysrun_shared_prefix && is_in_drive_c( sysrun_shared_prefix, name, len, TRUE )) return sysrun_shared_prefix;
    return config_dir;
}

/* A new folder in the root of C: (unix_name, in this process's prefix) goes to the place that all users share. */
static void use_shared_drive_c( char **unix_name )
{
    static const char drive[] = "/dosdevices/c:/";
    size_t len = strlen( config_dir );
    const char *leaf;
    struct stat st;
    char *path;

    if (strncmp( *unix_name, config_dir, len ) || strncmp( *unix_name + len, drive, sizeof(drive) - 1 )) return;
    leaf = *unix_name + len + sizeof(drive) - 1;
    leaf += strspn( leaf, "/" );
    len = strcspn( leaf, "/" );
    if (!len || leaf[len + strspn( leaf + len, "/" )]) return;
    if (asprintf( &path, "%s%s%.*s", sysrun_shared_prefix, drive, (int)len, leaf ) < 0) return;
    /* a file or a link has the name, which get_drive_prefix() does not count: somebody else's link must not be followed */
    if (!lstat( path, &st ))
    {
        free( path );
        return;
    }
    free( *unix_name );
    *unix_name = path;
}

/* is it a folder in the root of the shared drive C? */
static BOOL is_shared_folder( HANDLE handle )
{
    struct stat st, st_root;
    int fd, needs_close;
    BOOL ret = FALSE;
    char *path;

    if (asprintf( &path, "%s/dosdevices/c:", sysrun_shared_prefix ) < 0) return FALSE;
    if (!server_get_unix_fd( handle, 0, &fd, &needs_close, NULL, NULL ))
    {
        ret = !fstatat( fd, "..", &st, 0 ) && !stat( path, &st_root ) && st.st_dev == st_root.st_dev && st.st_ino == st_root.st_ino;
        if (needs_close) close( fd );
    }
    free( path );
    return ret;
}

/* The folders in the root of C: that get_drive_prefix() takes from another prefix, for a listing of the root. */
static void append_other_drive_c( struct dir_data *data, const UNICODE_STRING *mask, const char *prefix )
{
    WCHAR nameW[MAX_DIR_ENTRY_LEN + 1];
    struct dirent *de;
    struct stat st;
    char *path;
    int pos, len;
    DIR *dir;

    if (!(path = malloc( strlen(prefix) + sizeof("/dosdevices/c:/") + sizeof(de->d_name) ))) return;
    pos = sprintf( path, "%s/dosdevices/c:/", prefix );
    if ((dir = opendir( path )))
    {
        while ((de = readdir( dir )))
        {
            unsigned int count = data->count;

            if (!strcmp( de->d_name, "." ) || !strcmp( de->d_name, ".." )) continue;
            len = ntdll_umbstowcs( de->d_name, strlen(de->d_name), nameW, ARRAY_SIZE(nameW) );
            if (len <= 0 || len == ARRAY_SIZE(nameW) || nameW[len - 1] == '?') continue;  /* no reparse points */
            strcpy( path + pos, de->d_name );
            if (lstat( path, &st ) || !S_ISDIR( st.st_mode ) || is_in_drive_c( config_dir, nameW, len, FALSE )) continue;
            if (prefix != sysrun_other_prefix && is_in_drive_c( sysrun_other_prefix, nameW, len, TRUE )) continue;
            if (!append_entry( data, de->d_name, NULL, mask )) break;
            /* the entry is looked at by its name in the folder that is listed: this one by its full name */
            if (data->count > count && !(data->names[count].unix_name = add_dir_data_nameA( data, path )))
            {
                data->count = count;
                break;
            }
        }
        closedir( dir );
    }
    free( path );
}

/******************************************************************************
 *           nt_to_unix_file_name_no_root
 */
static NTSTATUS nt_to_unix_file_name_no_root( OBJECT_ATTRIBUTES *attr, UNICODE_STRING *nt_name,
                                              char **unix_name_ret, UINT disposition,
                                              BOOL open_reparse, unsigned int reparse_count )
{
    static const WCHAR unixW[] = {'u','n','i','x'};
    static const WCHAR invalid_charsW[] = { INVALID_NT_CHARS, 0 };

    NTSTATUS status = STATUS_SUCCESS;
    unsigned int nt_pos;
    const WCHAR *name;
    const char *base = config_dir;
    struct stat st;
    char *unix_name;
    int pos, ret, name_len, unix_len, prefix_len;
    WCHAR prefix[MAX_DIR_ENTRY_LEN + 1];
    BOOLEAN is_unix = FALSE;

    name     = attr->ObjectName->Buffer;
    name_len = attr->ObjectName->Length / sizeof(WCHAR);

    if (!name_len || name[0] != '\\') return STATUS_OBJECT_PATH_SYNTAX_BAD;

    if (!(nt_pos = get_dos_prefix_len( attr->ObjectName )))
        return STATUS_BAD_DEVICE_TYPE;  /* no DOS prefix, assume NT native name */

    name += nt_pos;
    name_len -= nt_pos;

    if (!name_len) return STATUS_OBJECT_NAME_INVALID;

    /* check for sub-directory */
    for (pos = 0; pos < name_len && pos <= MAX_DIR_ENTRY_LEN; pos++)
    {
        if (name[pos] == '\\') break;
        if (name[pos] < 32 || wcschr( invalid_charsW, name[pos] ))
            return STATUS_OBJECT_NAME_INVALID;
        prefix[pos] = (name[pos] >= 'A' && name[pos] <= 'Z') ? name[pos] + 'a' - 'A' : name[pos];
    }
    if (pos > MAX_DIR_ENTRY_LEN) return STATUS_OBJECT_NAME_INVALID;

    if (pos >= 4 && !memcmp( prefix, unixW, sizeof(unixW) ))
    {
        /* allow slash for unix namespace */
        if (pos > 4 && prefix[4] == '/') pos = 4;
        is_unix = pos == 4;
    }
    prefix_len = pos;
    prefix[prefix_len] = 0;

    if (sysrun_other_prefix && prefix_len == 2 && prefix[1] == ':' && prefix[0] >= 'a' && prefix[0] <= 'z')
    {
        for (pos = 2; pos < name_len && name[pos] == '\\'; pos++) /* nothing */;
        base = get_drive_prefix( prefix[0], name + pos, name_len - pos );
    }

    unix_len = name_len * 3 + MAX_DIR_ENTRY_LEN + 3;
    unix_len += strlen(base) + sizeof("/dosdevices/");
    if (!(unix_name = malloc( unix_len ))) return STATUS_NO_MEMORY;
    strcpy( unix_name, base );
    strcat( unix_name, "/dosdevices/" );
    pos = strlen(unix_name);

    ret = ntdll_wcstoumbs( prefix, prefix_len, unix_name + pos, unix_len - pos - 1, TRUE );
    if (ret <= 0)
    {
        free( unix_name );
        return STATUS_OBJECT_NAME_INVALID;
    }

    if (prefix_len == name_len)  /* no subdir, plain DOS device */
    {
        unix_name[pos + ret] = 0;
        *unix_name_ret = unix_name;
        return get_dos_device( unix_name_ret, pos );
    }
    pos += ret;

    /* check if prefix exists (except for DOS drives to avoid extra stat calls) */

    if (wcschr( prefix, '/' ))
    {
        free( unix_name );
        return STATUS_OBJECT_PATH_NOT_FOUND;
    }

    if (prefix_len != 2 || prefix[1] != ':')
    {
        unix_name[pos] = 0;
        if (lstat( unix_name, &st ) == -1 && errno == ENOENT)
        {
            if (!is_unix)
            {
                free( unix_name );
                return STATUS_BAD_DEVICE_TYPE;
            }
            pos = 0;  /* fall back to unix root */
        }
    }

    prefix_len++;  /* skip initial backslash */
    if (name_len > prefix_len && name[prefix_len] == '\\') prefix_len++;  /* allow a second backslash */
    nt_pos += prefix_len;

    status = lookup_unix_name( AT_FDCWD, attr, nt_name, nt_pos, &unix_name, unix_len,
                               pos, disposition, open_reparse, is_unix, reparse_count );
    if (status == STATUS_SUCCESS || status == STATUS_NO_SUCH_FILE)
    {
        *unix_name_ret = unix_name;
    }
    else
    {
        free( unix_name );
    }
    return status;
}


/* A name relative to C:\ that is in the other prefix: makes it a full one. */
static NTSTATUS make_drive_c_name( OBJECT_ATTRIBUTES *attr, UNICODE_STRING *nt_name )
{
    static const WCHAR drive_cW[] = {'\\','?','?','\\','C',':','\\'};
    UNICODE_STRING *name = attr->ObjectName;
    WCHAR *buffer;

    if (name->Length > 0xfff0 - sizeof(drive_cW)) return STATUS_NAME_TOO_LONG;
    if (!(buffer = malloc( sizeof(drive_cW) + name->Length ))) return STATUS_NO_MEMORY;
    memcpy( buffer, drive_cW, sizeof(drive_cW) );
    memcpy( buffer + ARRAY_SIZE(drive_cW), name->Buffer, name->Length );
    nt_name->Length = nt_name->MaximumLength = sizeof(drive_cW) + name->Length;
    if (name == nt_name) free( nt_name->Buffer );
    nt_name->Buffer = buffer;
    attr->RootDirectory = 0;
    attr->ObjectName = nt_name;
    return STATUS_SUCCESS;
}


/******************************************************************************
 *           nt_to_unix_file_name
 *
 * Convert a file name from NT namespace to Unix namespace.
 *
 * If disposition is not FILE_OPEN or FILE_OVERWRITE, the last path
 * element doesn't have to exist; in that case STATUS_NO_SUCH_FILE is
 * returned, but the unix name is still filled in properly.
 */
static NTSTATUS nt_to_unix_file_name( OBJECT_ATTRIBUTES *attr, UNICODE_STRING *nt_name,
                                      char **name_ret, UINT disposition, BOOL open_reparse )
{
    enum server_fd_type type;
    int root_fd, needs_close;
    const WCHAR *name;
    char *unix_name;
    int name_len, unix_len;
    NTSTATUS status;

    if (!attr->RootDirectory)  /* without root dir fall back to normal lookup */
        return nt_to_unix_file_name_no_root( attr, nt_name, name_ret, disposition, open_reparse, 0 );

    name     = attr->ObjectName->Buffer;
    name_len = attr->ObjectName->Length / sizeof(WCHAR);

    if (name_len && name[0] == '\\') return STATUS_INVALID_PARAMETER;

    unix_len = name_len * 3 + MAX_DIR_ENTRY_LEN + 3;
    if (!(unix_name = malloc( unix_len ))) return STATUS_NO_MEMORY;
    unix_name[0] = '.';

    if (!(status = server_get_unix_fd( attr->RootDirectory, 0, &root_fd, &needs_close, &type, NULL )))
    {
        if (type != FD_TYPE_DIR)
        {
            if (needs_close) close( root_fd );
            status = STATUS_BAD_DEVICE_TYPE;
        }
        else
        {
            struct stat st;
            int len;

            for (len = 0; len < name_len && name[len] != '\\'; len++) /* nothing */;
            /* (a new name as well: use_shared_drive_c() wants it in full) */
            if (sysrun_other_prefix && !fstat( root_fd, &st ) && st.st_dev == drive_c_root.dev && st.st_ino == drive_c_root.ino &&
                (get_drive_prefix( 'c', name, name_len ) != config_dir ||
                 (sysrun_shared_prefix && len && len <= MAX_DIR_ENTRY_LEN && !is_in_drive_c( config_dir, name, len, FALSE ))))
            {
                if (needs_close) close( root_fd );
                free( unix_name );
                if ((status = make_drive_c_name( attr, nt_name ))) return status;
                return nt_to_unix_file_name_no_root( attr, nt_name, name_ret, disposition, open_reparse, 0 );
            }
            status = lookup_unix_name( root_fd, attr, nt_name, 0, &unix_name, unix_len,
                                       1, disposition, open_reparse, FALSE, 0 );
            if (needs_close) close( root_fd );
        }
    }
    else if (status == STATUS_OBJECT_TYPE_MISMATCH) status = STATUS_BAD_DEVICE_TYPE;

    if (status == STATUS_SUCCESS || status == STATUS_NO_SUCH_FILE)
    {
        TRACE( "%s -> %s\n", debugstr_us(attr->ObjectName), debugstr_a(unix_name) );
        *name_ret = unix_name;
    }
    else
    {
        TRACE( "%s not found in %s\n", debugstr_wn(name, name_len), unix_name );
        free( unix_name );
    }
    return status;
}


/******************************************************************
 *		collapse_path
 *
 * Get rid of . and .. components in the path.
 */
static WCHAR *collapse_path( WCHAR *path )
{
    WCHAR *p, *start, *next;

    /* convert every / into a \ */
    for (p = path; *p; p++) if (*p == '/') *p = '\\';

    p = path + 4;
    while (*p && *p != '\\') p++;
    start = p + 1;

    /* collapse duplicate backslashes */
    next = start;
    for (p = next; *p; p++) if (*p != '\\' || next[-1] != '\\') *next++ = *p;
    *next = 0;

    p = start;
    while (*p)
    {
        if (*p == '.')
        {
            switch(p[1])
            {
            case '\\': /* .\ component */
                next = p + 2;
                memmove( p, next, (wcslen(next) + 1) * sizeof(WCHAR) );
                continue;
            case 0:  /* final . */
                if (p > start) p--;
                *p = 0;
                continue;
            case '.':
                if (p[2] == '\\')  /* ..\ component */
                {
                    next = p + 3;
                    if (p > start)
                    {
                        p--;
                        while (p > start && p[-1] != '\\') p--;
                    }
                    memmove( p, next, (wcslen(next) + 1) * sizeof(WCHAR) );
                    continue;
                }
                else if (!p[2])  /* final .. */
                {
                    if (p > start)
                    {
                        p--;
                        while (p > start && p[-1] != '\\') p--;
                        if (p > start) p--;
                    }
                    *p = 0;
                    continue;
                }
                break;
            }
        }
        /* skip to the next component */
        while (*p && *p != '\\') p++;
        if (*p == '\\')
        {
            /* remove last dot in previous dir name */
            if (p > start && p[-1] == '.') memmove( p-1, p, (wcslen(p) + 1) * sizeof(WCHAR) );
            else p++;
        }
    }

    /* remove trailing spaces and dots (yes, Windows really does that, don't ask) */
    while (p > start && (p[-1] == ' ' || p[-1] == '.')) p--;
    *p = 0;
    return path;
}


/* from MSDN */
#define MAXIMUM_REPARSE_COUNT 63


static NTSTATUS resolve_absolute_reparse_point( const WCHAR *target, unsigned int target_len,
        OBJECT_ATTRIBUTES *attr, UNICODE_STRING *nt_name, const WCHAR *remainder, unsigned int remainder_len,
        char **unix_name, UINT disposition, BOOL open_reparse, unsigned int reparse_count )
{
    WCHAR *new_nt_name;
    char *new_unix_name;
    NTSTATUS status;

    TRACE( "target %s\n", debugstr_wn(target, target_len) );

    /* glue together the target with the remainder of the path */

    if (!(new_nt_name = malloc( (target_len + 1 + remainder_len + 1) * sizeof(WCHAR) ))) return STATUS_NO_MEMORY;
    memcpy( new_nt_name, target, target_len * sizeof(WCHAR) );
    if (remainder_len)
    {
        if (new_nt_name[target_len - 1] != '\\')
            new_nt_name[target_len++] = '\\';
        memcpy( new_nt_name + target_len, remainder, remainder_len * sizeof(WCHAR) );
    }
    new_nt_name[target_len + remainder_len] = 0;

    free( nt_name->Buffer );
    nt_name->Buffer = new_nt_name;
    nt_name->Length = (target_len + remainder_len) * sizeof(WCHAR);
    nt_name->MaximumLength = nt_name->Length + sizeof(WCHAR);
    attr->RootDirectory = 0;
    attr->ObjectName = nt_name;

    status = nt_to_unix_file_name_no_root( attr, nt_name, &new_unix_name, disposition, open_reparse, reparse_count );
    if (!status || status == STATUS_NO_SUCH_FILE)
    {
        free( *unix_name );
        *unix_name = new_unix_name;
    }
    return status;
}


/* limited version of collapse_path() that only deals with . and .. elements
 * in relative symlinks */
static NTSTATUS collapse_relative_symlink( WCHAR *path, unsigned int len, unsigned int *ret_len,
                                           unsigned int *nt_pos, const char *unix_name, int *unix_len )
{
    const WCHAR *end = path + len;
    WCHAR *p, *start, *next;

    if (path[0] == '\\')
    {
        p = path + 4;
        while (*p && *p != '\\') p++;
        p++;
    }
    else
    {
        p = path;
    }
    start = p;

    while (p < end)
    {
        if (*p == '.')
        {
            if (p + 1 == end) /* final . */
            {
                if (p > start) p--;
                end = p;
                continue;
            }
            else if (p[1] == '\\') /* .\ component */
            {
                next = p + 2;
                memmove( p, next, (end - next) * sizeof(WCHAR) );
                end -= 2;
                continue;
            }
            else if (p[1] == '.')
            {
                if (p + 2 == end) /* final .. */
                {
                    if (p == start) return STATUS_IO_REPARSE_DATA_INVALID;
                    p--;
                    while (p > start && p[-1] != '\\') p--;
                    if (p > start) p--;
                    end = p;
                    if (p - path < *nt_pos)
                    {
                        while (*unix_len && unix_name[*unix_len - 1] != '/') --*unix_len;
                        if (*unix_len) --*unix_len;
                        *nt_pos = p - path;
                    }
                    continue;
                }
                else if (p[2] == '\\') /* ..\ component */
                {
                    if (p == start) return STATUS_IO_REPARSE_DATA_INVALID;
                    next = p + 3;
                    p--;
                    while (p > start && p[-1] != '\\') p--;
                    memmove( p, next, (end - next) * sizeof(WCHAR) );
                    end -= (next - p);
                    if (p - path < *nt_pos)
                    {
                        while (*unix_len && unix_name[*unix_len - 1] != '/') --*unix_len;
                        if (*unix_len) --*unix_len;
                        *nt_pos = p - path;
                    }
                    continue;
                }
            }
        }

        /* skip to the next component */
        while (p < end && *p != '\\') p++;
        if (p < end) p++;
    }

    *ret_len = end - path;
    return STATUS_SUCCESS;
}


static NTSTATUS resolve_reparse_point( int fd, int root_fd, OBJECT_ATTRIBUTES *attr, UNICODE_STRING *nt_name,
        unsigned int nt_pos, unsigned int reparse_len, char **unix_name, int unix_len, int pos,
        UINT disposition, BOOL open_reparse, BOOL is_unix, unsigned int reparse_count )
{
    const WCHAR *name = attr->ObjectName->Buffer;
    unsigned int name_len = attr->ObjectName->Length / sizeof(WCHAR);
    const WCHAR *remainder = name + nt_pos + reparse_len;
    unsigned int remainder_len = name_len - (nt_pos + reparse_len);
    REPARSE_DATA_BUFFER *data;
    NTSTATUS status;
    int size;

    if (reparse_count++ >= MAXIMUM_REPARSE_COUNT)
    {
        WARN( "too many reparse points\n" );
        return STATUS_REPARSE_POINT_NOT_RESOLVED;
    }

    if (!(data = malloc( MAXIMUM_REPARSE_DATA_BUFFER_SIZE ))) return STATUS_NO_MEMORY;

    if ((size = xattr_fget( fd, XATTR_REPARSE, data, MAXIMUM_REPARSE_DATA_BUFFER_SIZE )) < 0)
    {
        ERR( "failed to read: %s\n", strerror(errno) );
        free( data );
        return errno_to_status( errno );
    }

    TRACE( "size %d tag %#x\n", size, data->ReparseTag );

    if (size < sizeof(*data))
    {
        free( data );
        return STATUS_IO_REPARSE_DATA_INVALID;
    }

    switch (data->ReparseTag)
    {
    case IO_REPARSE_TAG_SYMLINK:
    {
        const WCHAR *target = data->SymbolicLinkReparseBuffer.PathBuffer
                        + data->SymbolicLinkReparseBuffer.SubstituteNameOffset / sizeof(WCHAR);
        USHORT target_len = data->SymbolicLinkReparseBuffer.SubstituteNameLength / sizeof(WCHAR);

        if (data->SymbolicLinkReparseBuffer.Flags & SYMLINK_FLAG_RELATIVE)
        {
            unsigned int collapsed_len;
            WCHAR *new_nt_name;

            TRACE( "target %s\n", debugstr_wn(target, target_len) );

            if (!target_len)
            {
                free( data );
                return STATUS_IO_REPARSE_DATA_INVALID;
            }

            if (!(new_nt_name = malloc( (nt_pos + target_len + 1 + remainder_len + 1) * sizeof(WCHAR) )))
            {
                free( data );
                return STATUS_NO_MEMORY;
            }

            memcpy( new_nt_name, name, nt_pos * sizeof(WCHAR) );
            memcpy( new_nt_name + nt_pos, target, target_len * sizeof(WCHAR) );

            if ((status = collapse_relative_symlink( new_nt_name, nt_pos + target_len,
                                                     &collapsed_len, &nt_pos, *unix_name, &pos )))
            {
                if (attr->RootDirectory)
                {
                    /* FIXME: it's legal to unwind past the root directory (but
                     * not past the volume root), which we can't detect here.
                     * We need to retrieve the whole NT name */
                    FIXME( "attempt to unwind past root directory %s\n", debugstr_wn(target, target_len) );
                }
                free( new_nt_name );
                free( data );
                return status;
            }

            if (remainder_len)
            {
                if (new_nt_name[collapsed_len - 1] != '\\')
                    new_nt_name[collapsed_len++] = '\\';
                memcpy( new_nt_name + collapsed_len, remainder, remainder_len * sizeof(WCHAR) );
            }
            new_nt_name[collapsed_len + remainder_len] = 0;

            free( nt_name->Buffer );
            nt_name->Buffer = new_nt_name;
            nt_name->Length = (collapsed_len + remainder_len) * sizeof(WCHAR);
            nt_name->MaximumLength = nt_name->Length + sizeof(WCHAR);
            attr->ObjectName = nt_name;

            status = lookup_unix_name( root_fd, attr, nt_name, nt_pos, unix_name, unix_len, pos,
                                       disposition, open_reparse, is_unix, reparse_count );
        }
        else
        {
            status = resolve_absolute_reparse_point( target, target_len, attr, nt_name,
                                                     remainder, remainder_len, unix_name,
                                                     disposition, open_reparse, reparse_count );
        }
        break;
    }

    case IO_REPARSE_TAG_MOUNT_POINT:
    {
        const WCHAR *target = data->MountPointReparseBuffer.PathBuffer
                        + data->MountPointReparseBuffer.SubstituteNameOffset / sizeof(WCHAR);
        USHORT target_len = data->MountPointReparseBuffer.SubstituteNameLength / sizeof(WCHAR);

        status = resolve_absolute_reparse_point( target, target_len, attr, nt_name, remainder, remainder_len,
                                                 unix_name, disposition, open_reparse, reparse_count );
        break;
    }

    default:
        if (!IsReparseTagDirectory(data->ReparseTag))
        {
            status = STATUS_IO_REPARSE_TAG_NOT_HANDLED;
            break;
        }

        /* Directory reparse tags can be opened as normal directories.
         * This is doable, but tricky, and unlikely to be needed. */
        FIXME( "directory reparse tag %#x\n", data->ReparseTag );
        status = STATUS_NOT_IMPLEMENTED;
        break;
    }

    free( data );
    return status;
}


/***********************************************************************
 *           find_drive_nt_root
 */
static NTSTATUS find_drive_nt_root( char *unix_name, unsigned int len,
                                    WCHAR **nt_name, UINT disposition )
{
    unsigned int i, pos, lenW;
    WCHAR *buffer;
    NTSTATUS status = STATUS_SUCCESS;
    struct stat st;
    struct file_identity info[MAX_DOS_DRIVES];

    *nt_name = NULL;

    /* get device and inode of all drives */
    if (!get_drives_info( info )) return STATUS_OBJECT_PATH_NOT_FOUND;

    /* strip off trailing slashes */
    while (len > 1 && unix_name[len - 1] == '/') len--;
    unix_name[len] = 0;

    for (pos = len; pos; pos = remove_last_component( unix_name, pos ))
    {
        char prev = unix_name[pos];
        unix_name[pos] = 0;
        if (stat( unix_name, &st ))
        {
            if (pos < len) return STATUS_OBJECT_PATH_NOT_FOUND;
            if (disposition == FILE_OPEN || disposition == FILE_OVERWRITE)
                return STATUS_OBJECT_NAME_NOT_FOUND;
            status = STATUS_NO_SUCH_FILE;
            continue;
        }
        unix_name[pos] = prev;
        if (!S_ISDIR( st.st_mode )) continue;

        /* find the drive */
        for (i = 0; i < MAX_DOS_DRIVES; i++)
        {
            if (info[i].dev != st.st_dev || info[i].ino != st.st_ino) continue;
            while (pos < len && unix_name[pos] == '/') pos++;
            len -= pos;
            buffer = malloc( (len + ARRAY_SIZE(dos_prefixW) + 1) * sizeof(WCHAR) );
            if (!buffer) return STATUS_NO_MEMORY;
            memcpy( buffer, dos_prefixW, sizeof(dos_prefixW) );
            buffer[4] += i;
            lenW = ARRAY_SIZE(dos_prefixW);
            lenW += ntdll_umbstowcs( unix_name + pos, len, buffer + lenW, len );
            buffer[lenW] = 0;
            *nt_name = collapse_path( buffer );
            return status;
        }
        if (pos <= 1) break;
    }
    return status;
}


/******************************************************************
 *           unix_to_nt_file_name
 */
NTSTATUS unix_to_nt_file_name( const char *unix_name, WCHAR **nt, UINT disposition )
{
    NTSTATUS status;
    WCHAR *buffer;
    ULONG len = strlen(unix_name) + 1;
    char *name = strdup( unix_name );

    *nt = NULL;
    if (!name) return STATUS_NO_MEMORY;
    status = find_drive_nt_root( name, len - 1, &buffer, disposition );
    free( name );
    if (status && status != STATUS_NO_SUCH_FILE) return status;

    if (!buffer)  /* conversion failed, return \\?\unix path */
    {
        if (!(buffer = malloc( sizeof(unix_prefixW) + len * sizeof(WCHAR) ))) return STATUS_NO_MEMORY;
        memcpy( buffer, unix_prefixW, sizeof(unix_prefixW) );
        ntdll_umbstowcs( unix_name, len, buffer + ARRAY_SIZE(unix_prefixW), len );
        collapse_path( buffer );
    }

    *nt = buffer;
    return status;
}


/******************************************************************
 *           ntdll_get_dos_file_name
 */
NTSTATUS ntdll_get_dos_file_name( const char *unix_name, WCHAR **dos, UINT disposition )
{
    WCHAR *buffer;
    NTSTATUS status = unix_to_nt_file_name( unix_name, &buffer, disposition );

    if (buffer)
    {
        if (buffer[5] == ':') memmove( buffer, buffer + 4, (wcslen(buffer + 4) + 1) * sizeof(WCHAR) );
        else buffer[1] = '\\';
    }
    *dos = buffer;
    return status;
}


/* remove trailing backslash from NT name; helper for get_nt_and_unix_names */
static void remove_trailing_backslash( OBJECT_ATTRIBUTES *attr, UNICODE_STRING *nt_name )
{
    UNICODE_STRING *obj_name = attr->ObjectName;
    ULONG len = obj_name->Length / sizeof(WCHAR);

    if (!len || obj_name->Buffer[len - 1] != '\\') return;
    if (!attr->RootDirectory)
    {
        ULONG i, count = 0;
        for (i = 0; i < len; i++) if (obj_name->Buffer[i] == '\\') count++;
        if (count <= 3) return;
    }
    if (obj_name != nt_name)  /* not already redirected, make a copy */
    {
        nt_name->Length = nt_name->MaximumLength = obj_name->Length;
        if (!(nt_name->Buffer = malloc( nt_name->MaximumLength ))) return;
        memcpy( nt_name->Buffer, obj_name->Buffer, nt_name->Length );
        attr->ObjectName = nt_name;
    }

    nt_name->Length -= sizeof(WCHAR);
    nt_name->Buffer[len - 1] = 0;
}

/***********************************************************************
 *           get_nt_and_unix_names
 *
 * Get the true NT name (potentially after wow64 redirection) and the
 * Unix name to open a file.
 *
 * If disposition is not FILE_OPEN or FILE_OVERWRITE, the last path
 * element doesn't have to exist; in that case STATUS_NO_SUCH_FILE is
 * returned, but the names are still filled in properly.
 *
 * nt_name.Buffer and unix_name must be freed by caller in all cases.
 */
NTSTATUS get_nt_and_unix_names( OBJECT_ATTRIBUTES *attr, UNICODE_STRING *nt_name,
                                char **unix_name_ret, UINT disposition, BOOL open_reparse )
{
    ULONG lenA, lenW = attr->ObjectName->Length / sizeof(WCHAR);
    UNICODE_STRING *orig = attr->ObjectName;
    NTSTATUS status;

    nt_name->Buffer = NULL;
    *unix_name_ret = NULL;

    if (!attr->RootDirectory && lenW > ARRAY_SIZE(unix_prefixW) &&
        !wcsncmp( attr->ObjectName->Buffer, unix_prefixW, ARRAY_SIZE(unix_prefixW) ))
    {
        const WCHAR *name = attr->ObjectName->Buffer + ARRAY_SIZE(unix_prefixW);
        char *unix_name;
        WCHAR *buffer;

        lenW -= ARRAY_SIZE(unix_prefixW);
        *unix_name_ret = unix_name = malloc( lenW * 3 + 1 );
        if (!unix_name) return STATUS_NO_MEMORY;
        lenA = ntdll_wcstoumbs( name, lenW, unix_name, lenW * 3, FALSE );
        for (ULONG i = 0; i < lenA; i++) if (unix_name[i] == '\\') unix_name[i] = '/';

        status = find_drive_nt_root( unix_name, lenA, &buffer, disposition );
        if (buffer)
        {
            init_unicode_string( nt_name, buffer );
            attr->ObjectName = nt_name;
        }
    }
    else
    {
#ifndef _WIN64
        get_redirect( attr, nt_name );
#endif
        status = nt_to_unix_file_name( attr, nt_name, unix_name_ret, disposition, open_reparse );
    }

    if (!status || status == STATUS_NO_SUCH_FILE)
    {
        remove_trailing_backslash( attr, nt_name );
        TRACE( "%s -> ret %x nt %s unix %s\n", debugstr_us(orig),
               status, debugstr_us(attr->ObjectName), debugstr_a(*unix_name_ret) );
    }
    else TRACE( "%s -> ret %x\n", debugstr_us(orig), status );
    return status;
}


/***********************************************************************
 *           get_full_path
 *
 * Simplified version of RtlGetFullPathName_U.
 */
NTSTATUS get_full_path( char *name, const WCHAR *curdir, UNICODE_STRING *nt_name )
{
    WCHAR *ret;
    ULONG prefix_len, len = max( ARRAY_SIZE(unix_prefixW), wcslen(curdir) ) + strlen(name) + 1;

    /* special case for Unix file name */
    if (name[0] == '/' && !find_drive_nt_root( name, strlen(name), &ret, FILE_OPEN ) && ret) goto done;

    if (!(ret = malloc( len * sizeof(WCHAR) ))) return STATUS_NO_MEMORY;

    if (IS_SEPARATOR(name[0]) && name[1] == '?' && name[2] == '?' && IS_SEPARATOR(name[3]))  /* \??\ */
    {
        prefix_len = 0;
    }
    else if (IS_SEPARATOR(name[0]) && IS_SEPARATOR(name[1]))  /* \\ prefix */
    {
        if ((name[2] == '.' || name[2] == '?') && IS_SEPARATOR(name[3])) /* \\?\ device */
        {
            name += 4;
            memcpy( ret, nt_prefixW, sizeof(nt_prefixW) );
            prefix_len = ARRAY_SIZE(nt_prefixW);
        }
        else  /* UNC path */
        {
            name += 2;
            memcpy( ret, unc_prefixW, sizeof(unc_prefixW) );
            prefix_len = ARRAY_SIZE(unc_prefixW);
        }
    }
    else if (name[0] == '/') /* Unix path */
    {
        /* if we got here, there is no DOS drive */
        memcpy( ret, unix_prefixW, sizeof(unix_prefixW) );
        prefix_len = ARRAY_SIZE(unix_prefixW);
    }
    else if (name[0] == '\\')  /* absolute path */
    {
        memcpy( ret, dos_prefixW, sizeof(dos_prefixW) );
        prefix_len = ARRAY_SIZE(dos_prefixW);
        ret[4] = curdir[4];
    }
    else if (name[0] && name[1] == ':')  /* drive letter */
    {
        memcpy( ret, dos_prefixW, sizeof(dos_prefixW) );
        prefix_len = ARRAY_SIZE(dos_prefixW);
        ret[4] = towupper(name[0]);
        name += 2;
    }
    else  /* relative path */
    {
        prefix_len = wcslen( curdir );
        memcpy( ret, curdir, prefix_len * sizeof(WCHAR) );
    }

    ntdll_umbstowcs( name, strlen(name) + 1, ret + prefix_len, len - prefix_len );
    collapse_path( ret );
 done:
    init_unicode_string( nt_name, ret );
    return STATUS_SUCCESS;
}


/***********************************************************************
 *           get_nt_path
 *
 * Simplified version of RtlDosPathNameToNtPathName_U.
 */
NTSTATUS get_nt_path( const WCHAR *name, UNICODE_STRING *nt_name )
{
    ULONG len = wcslen( name );
    WCHAR *ret, *p;

    nt_name->Buffer = NULL;
    if (!(ret = p = malloc( (len + 8) * sizeof(WCHAR) ))) return STATUS_NO_MEMORY;

    if (name[0] == '\\' && name[1] == '\\')
    {
        if ((name[2] == '.' || name[2] == '?') && name[3] == '\\')
        {
            memcpy( p, nt_prefixW, sizeof(nt_prefixW) );
            p += ARRAY_SIZE( nt_prefixW );
            name += 4;
        }
        else
        {
            memcpy( p, unc_prefixW, sizeof(unc_prefixW) );
            p += ARRAY_SIZE( unc_prefixW );
            name += 2;
        }
    }
    else if (wcsncmp( name, nt_prefixW, ARRAY_SIZE(nt_prefixW) ))
    {
        memcpy( p, nt_prefixW, sizeof(nt_prefixW) );
        p += ARRAY_SIZE( nt_prefixW );
    }
    wcscpy( p, name );
    collapse_path( ret );
    init_unicode_string( nt_name, ret );
    return STATUS_SUCCESS;
}


/***********************************************************************
 *           ntdll_get_unix_file_name
 */
NTSTATUS ntdll_get_unix_file_name( const WCHAR *dos, char **unix_name, UINT disposition )
{
    UNICODE_STRING nt_name, true_nt_name;
    OBJECT_ATTRIBUTES attr;
    char *buffer = NULL;
    NTSTATUS status = get_nt_path( dos, &nt_name );

    if (status) return status;
    InitializeObjectAttributes( &attr, &nt_name, 0, 0, NULL );
    status = get_nt_and_unix_names( &attr, &true_nt_name, &buffer, disposition, FALSE );
    free( nt_name.Buffer );
    free( true_nt_name.Buffer );

    if (!status || status == STATUS_NO_SUCH_FILE)
    {
        /* remove dosdevices prefix for z: drive if it points to the Unix root */
        if (!strncmp( buffer, config_dir, strlen(config_dir) ) &&
            !strncmp( buffer + strlen(config_dir), "/dosdevices/z:/", 15 ))
        {
            struct stat st1, st2;
            BOOL is_root;
            char *p = buffer + strlen(config_dir) + 14;
            *p = 0;
            is_root = !stat( buffer, &st1 ) && !stat( "/", &st2 ) &&
                      st1.st_dev == st2.st_dev && st1.st_ino == st2.st_ino;
            *p = '/';
            if (is_root) memmove( buffer, p, strlen(p) + 1 );
        }
        *unix_name = buffer;
    }
    else free( buffer );

    return status;
}


NTSTATUS ntdll_unmount_device( int fd, char *mount_point )
{
    NTSTATUS status;
    struct stat st;
#ifdef __APPLE__
    static char diskutil[] = "diskutil";
    static char unmount[] = "unmount";
    char *argv[4] = {diskutil, unmount, mount_point, NULL};
#else
    static char umount[] = "umount";
    char *argv[3] = {umount, mount_point, NULL};
#endif

    if (fstat( fd, &st ) == -1)
        return STATUS_INVALID_PARAMETER;

    SERVER_START_REQ( unmount_device )
    {
        req->dev = st.st_rdev;
        status = wine_server_call( req );
    }
    SERVER_END_REQ;

    if (!mount_point)
        return status;

    __wine_unix_spawnvp( argv, TRUE );

#ifdef linux
    /* umount will fail to release the loop device since we still have a
     * handle to it, so we release it here */
    if (major( st.st_rdev ) == LOOP_MAJOR)
        ioctl( fd, 0x4c01 /* LOOP_CLR_FD */, 0 );
#endif
    /* Add in a small delay. Without this subsequent tasks like
     * IOCTL_STORAGE_EJECT_MEDIA might fail. */
    usleep( 100000 );

    return status;
}


/******************************************************************************
 *              open_unix_file
 *
 * Helper for NtCreateFile that takes a Unix path.
 */
NTSTATUS open_unix_file( HANDLE *handle, const char *unix_name, ACCESS_MASK access,
                         OBJECT_ATTRIBUTES *attr, ULONG attributes, ULONG sharing, ULONG disposition,
                         ULONG options, void *ea_buffer, ULONG ea_length )
{
    struct object_attributes *objattr;
    unsigned int status;
    data_size_t len;

    if ((status = wine_server_alloc_object_attributes( attr, &objattr, &len ))) return status;

    SERVER_START_REQ( create_file )
    {
        req->access     = access;
        req->sharing    = sharing;
        req->create     = disposition;
        req->options    = options;
        req->attrs      = attributes;
        wine_server_add_data( req, objattr, len );
        wine_server_add_data( req, unix_name, strlen(unix_name) );
        status = wine_server_call( req );
        *handle = wine_server_ptr_handle( reply->handle );
    }
    SERVER_END_REQ;
    free( objattr );
    return status;
}


static BOOL check_dir_prefix( const char *target, const char *dir )
{
    char canonical[PATH_MAX];
    size_t len;

    if (!dir || !realpath( dir, canonical )) return FALSE;
    len = strlen( canonical );
    if (!strncmp( target, canonical, len ) && (target[len] == '/' || target[len] == 0))
        return TRUE;
    return FALSE;
}

static BOOL is_in_wine_dll_dirs( const char *target )
{
    int i;
    if (!target) return FALSE;
    if (build_dir && check_dir_prefix( target, build_dir )) return TRUE;
    if (dll_paths)
    {
        for (i = 0; dll_paths[i]; i++)
            if (check_dir_prefix( target, dll_paths[i] )) return TRUE;
    }
    if (system_dll_paths)
    {
        for (i = 0; system_dll_paths[i]; i++)
            if (check_dir_prefix( target, system_dll_paths[i] )) return TRUE;
    }
    return FALSE;
}

/* The new file of a copy-on-write break. An elevated program's in the machine root must not be this uid's, or every
 * program of the user could change a DLL that all users load: the server makes it (WineExplorer BXSRV-25). So it does for session 0's
 * programs (BXSRV-38). folder: the server's handle of dir_fd, 0 for a program with no more than the user's rights. */
static int create_cow_file( HANDLE folder, int dir_fd, const char *name, mode_t mode )
{
    UNICODE_STRING no_name = { 0 };
    OBJECT_ATTRIBUTES attr;
    int fd, ret = -1, needs_close;
    HANDLE handle;

    if (!folder) return openat( dir_fd, name, O_WRONLY | O_CREAT | O_EXCL, mode );

    InitializeObjectAttributes( &attr, &no_name, 0, folder, NULL );
    if (open_unix_file( &handle, name, FILE_WRITE_DATA | SYNCHRONIZE, &attr, 0, 0, FILE_CREATE,
                        FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0 )) return -1;
    if (!server_get_unix_fd( handle, FILE_WRITE_DATA, &fd, &needs_close, NULL, NULL ))
    {
        ret = dup( fd );
        if (needs_close) close( fd );
    }
    NtClose( handle );
    return ret;
}

/* The folder of a name, opened by the server, which does not lead the program over a user's link (BXSRV-37, 38) */
static HANDLE open_cow_folder( const char *unix_name, HANDLE root )
{
    const char *end = strrchr( unix_name, '/' );
    UNICODE_STRING no_name = { 0 };
    OBJECT_ATTRIBUTES attr;
    HANDLE handle = 0;
    char *folder;

    if (!end) folder = strdup( "." );
    else folder = strndup( unix_name, max( end - unix_name, 1 ));
    if (!folder) return 0;
    InitializeObjectAttributes( &attr, &no_name, 0, *unix_name == '/' ? 0 : root, NULL );
    /* (no access that takes part in the sharing check: a program that has the folder open for itself must not stop a DLL's replacement) */
    if (open_unix_file( &handle, folder, FILE_READ_ATTRIBUTES | SYNCHRONIZE, &attr, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        FILE_OPEN, FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0 )) handle = 0;
    free( folder );
    return handle;
}

static void cow_break_symlink( HANDLE folder, int dir_fd, const char *unix_name, BOOL truncate_only )
{
    struct stat st_link, st_target;
    char resolved[PATH_MAX];
    char tmp[PATH_MAX];
    int fd_src = -1, fd_dst = -1;
    size_t name_len = strlen( unix_name );
    BOOL executable = name_len > 4 && (!strcasecmp( unix_name + name_len - 4, ".exe" ) || !strcasecmp( unix_name + name_len - 4, ".com" ));
    mode_t cow_mode;
    ssize_t n;
    char buf[65536];

    if (fstatat( dir_fd, unix_name, &st_link, AT_SYMLINK_NOFOLLOW ) != 0 || !S_ISLNK( st_link.st_mode ))
        return;

    if (dir_fd == AT_FDCWD)
    {
        if (!realpath( unix_name, resolved )) return;
    }
    else
    {
        char dir_path[PATH_MAX];
        char proc_path[64];
        char full_link[PATH_MAX * 2];
        ssize_t len;
        snprintf( proc_path, sizeof(proc_path), "/proc/self/fd/%d", dir_fd );
        if ((len = readlink( proc_path, dir_path, sizeof(dir_path) - 1 )) <= 0) return;
        dir_path[len] = 0;
        snprintf( full_link, sizeof(full_link), "%s/%s", dir_path, unix_name );
        if (!realpath( full_link, resolved )) return;
    }

    if (stat( resolved, &st_target ) != 0 || !S_ISREG( st_target.st_mode ))
        return;

    if (!is_in_wine_dll_dirs( resolved ))
        return;

    cow_mode = (st_target.st_mode & 0777) | ((st_target.st_mode & S_IWUSR) ? S_IWGRP : 0);

    /* the server goes by the name for the executable bits */
    snprintf( tmp, sizeof(tmp), "%s.cow.%d%s", unix_name, (int)getpid(), executable ? ".exe" : "" );

    if (!truncate_only)
    {
        if ((fd_src = open( resolved, O_RDONLY )) == -1)
            return;
        if ((fd_dst = create_cow_file( folder, dir_fd, tmp, cow_mode )) == -1)
        {
            close( fd_src );
            return;
        }
        while ((n = read( fd_src, buf, sizeof(buf) )) > 0)
        {
            if (write( fd_dst, buf, n ) != n)
            {
                close( fd_src );
                close( fd_dst );
                unlinkat( dir_fd, tmp, 0 );
                return;
            }
        }
        close( fd_src );
        close( fd_dst );
    }
    else
    {
        if ((fd_dst = create_cow_file( folder, dir_fd, tmp, cow_mode )) == -1)
            return;
        close( fd_dst );
    }

    if (renameat( dir_fd, tmp, dir_fd, unix_name ) == -1)
    {
        unlinkat( dir_fd, tmp, 0 );
    }
}

static void check_cow_break_symlink( HANDLE root, int root_fd, const char *unix_name, ACCESS_MASK access, ULONG disposition, ULONG options )
{
    const BOOL truncate_only = (disposition == FILE_OVERWRITE || disposition == FILE_OVERWRITE_IF || disposition == FILE_SUPERSEDE);
    const char *leaf = strrchr( unix_name, '/' );
    struct stat st;
    int dir_fd = (root_fd != -1) ? root_fd : AT_FDCWD, needs_close;
    HANDLE folder;

    /* Do not break on delete */
    if (options & FILE_DELETE_ON_CLOSE)
        return;

    /* Only break for data writes, overwrite, supersede, or truncation */
    if (!(access & (FILE_WRITE_DATA | FILE_APPEND_DATA | GENERIC_WRITE | GENERIC_ALL)) && !truncate_only)
        return;

    if (!sysrun_client_is_system() && peb->SessionId)
    {
        cow_break_symlink( 0, dir_fd, unix_name, truncate_only );
        return;
    }

    /* A program with more than the user's rights: the folder is opened once and everything done in it, so that somebody who exchanges a
     * folder on the way cannot have the new file made in one place and put into another. The first look only saves the open for the
     * usual file, which is no link */
    if (fstatat( dir_fd, unix_name, &st, AT_SYMLINK_NOFOLLOW ) || !S_ISLNK( st.st_mode )) return;
    if (!(folder = open_cow_folder( unix_name, root ))) return;
    if (!server_get_unix_fd( folder, 0, &dir_fd, &needs_close, NULL, NULL ))
    {
        cow_break_symlink( folder, dir_fd, leaf ? leaf + 1 : unix_name, truncate_only );
        if (needs_close) close( dir_fd );
    }
    NtClose( folder );
}


/* WineExplorer B429: who overwrites a file replaces its attributes, too. Unix keeps the mode. A read-only file can be overwritten
 * only by those who don't need its write permission: an elevated program in the machine root, and root. */
static void replace_readonly_attribute( HANDLE handle, UINT attributes )
{
    int fd, needs_close;
    struct stat st;

    if (server_get_unix_fd( handle, 0, &fd, &needs_close, NULL, NULL )) return;
    if (!fstat( fd, &st ) && S_ISREG( st.st_mode ) && !(st.st_mode & S_IWUSR) &&
        fd_set_file_info( fd, attributes, FALSE ) && sysrun_client_is_system())
    {
        /* the file belongs to another uid */
        SERVER_START_REQ( set_owned_file_info )
        {
            req->handle      = wine_server_obj_handle( handle );
            req->attributes  = attributes;
            req->atime       = 0;
            req->mtime       = 0;
            req->force_xattr = FALSE;
            if (wine_server_call( req )) WARN( "%p stays read-only\n", handle );
        }
        SERVER_END_REQ;
    }
    if (needs_close) close( fd );
}


/******************************************************************************
 *              NtCreateFile   (NTDLL.@)
 */
NTSTATUS WINAPI NtCreateFile( HANDLE *handle, ACCESS_MASK access, OBJECT_ATTRIBUTES *attr,
                              IO_STATUS_BLOCK *io, LARGE_INTEGER *alloc_size,
                              ULONG attributes, ULONG sharing, ULONG disposition,
                              ULONG options, void *ea_buffer, ULONG ea_length )
{
    OBJECT_ATTRIBUTES new_attr;
    UNICODE_STRING nt_name;
    char *unix_name = NULL;
    BOOL name_hidden = FALSE;
    BOOL created = FALSE;
    unsigned int status;

    TRACE( "handle=%p access=%08x name=%s objattr=%08x root=%p sec=%p io=%p alloc_size=%p "
           "attr=%08x sharing=%08x disp=%d options=%08x ea=%p.0x%08x\n",
           handle, access, debugstr_us(attr->ObjectName), attr->Attributes,
           attr->RootDirectory, attr->SecurityDescriptor, io, alloc_size,
           attributes, sharing, disposition, options, ea_buffer, ea_length );

    *handle = 0;
    if (!attr || !attr->ObjectName) return STATUS_INVALID_PARAMETER;

    if ((options & (FILE_SYNCHRONOUS_IO_ALERT | FILE_SYNCHRONOUS_IO_NONALERT)) && !(access & SYNCHRONIZE))
        return STATUS_INVALID_PARAMETER;

    if (alloc_size) FIXME( "alloc_size not supported\n" );

    new_attr = *attr;
    if (options & FILE_OPEN_BY_FILE_ID)
    {
        status = file_id_to_unix_file_name( &new_attr, &unix_name, &nt_name );
        if (!status) new_attr.ObjectName = &nt_name;
    }
    else status = get_nt_and_unix_names( &new_attr, &nt_name, &unix_name, disposition,
                                         options & FILE_OPEN_REPARSE_POINT );

    if (status == STATUS_BAD_DEVICE_TYPE)
    {
        status = server_open_file_object( handle, access, &new_attr, sharing, options );
        if (status == STATUS_SUCCESS) io->Information = FILE_OPENED;
        goto done;
    }

    if (status == STATUS_NO_SUCH_FILE && disposition != FILE_OPEN && disposition != FILE_OVERWRITE)
    {
        created = TRUE;
        status = STATUS_SUCCESS;
        /* (an elevated program makes the machine's folders) */
        if ((options & FILE_DIRECTORY_FILE) && sysrun_shared_prefix && !sysrun_user_name) use_shared_drive_c( &unix_name );
    }

    if (status == STATUS_SUCCESS)
    {
        int root_fd = -1, needs_close = 0;
        if (new_attr.RootDirectory)
        {
            enum server_fd_type type;
            if (server_get_unix_fd( new_attr.RootDirectory, 0, &root_fd, &needs_close, &type, NULL ))
                root_fd = -1;
        }
        check_cow_break_symlink( new_attr.RootDirectory, root_fd, unix_name, access, disposition, options );
        if (needs_close) close( root_fd );

        name_hidden = is_hidden_file( unix_name );
        status = open_unix_file( handle, unix_name, access, &new_attr, attributes,
                                 sharing, disposition, options, ea_buffer, ea_length );
    }
    else WARN( "%s not found (%x)\n", debugstr_us(attr->ObjectName), status );

    if (status == STATUS_SUCCESS)
    {
        if (created) io->Information = FILE_CREATED;
        else switch(disposition)
        {
        case FILE_SUPERSEDE:
            io->Information = FILE_SUPERSEDED;
            break;
        case FILE_CREATE:
            io->Information = FILE_CREATED;
            break;
        case FILE_OPEN:
        case FILE_OPEN_IF:
            io->Information = FILE_OPENED;
            break;
        case FILE_OVERWRITE:
        case FILE_OVERWRITE_IF:
            io->Information = FILE_OVERWRITTEN;
            break;
        }

        if (io->Information == FILE_CREATED &&
            ((attributes & ((options & FILE_DIRECTORY_FILE) ? XATTR_DIR_ATTRIBS_MASK : XATTR_ATTRIBS_MASK)) ||
             name_hidden))
        {
            int fd, needs_close;

            /* set any DOS extended attributes; a new directory keeps read-only there (Windows 11: created
             * read-only, files can still be created in it) */
            if (!server_get_unix_fd( *handle, 0, &fd, &needs_close, NULL, NULL ))
            {
                BOOL is_dir = !!(options & FILE_DIRECTORY_FILE);
                int ret = fd_set_dos_attrib( fd, attributes, TRUE, is_dir );

                /* WineExplorer B429: the owner of an elevated program's file in the machine root is another uid, and
                 * read-only it takes the attribute from its owner only. Not for others: this sets the mode, too */
                if (ret == -1 && errno == EACCES && !is_dir && (attributes & FILE_ATTRIBUTE_READONLY) &&
                    sysrun_client_is_system())
                {
                    SERVER_START_REQ( set_owned_file_info )
                    {
                        req->handle      = wine_server_obj_handle( *handle );
                        req->attributes  = attributes;
                        req->atime       = 0;
                        req->mtime       = 0;
                        req->force_xattr = TRUE;
                        if (!wine_server_call( req )) ret = 0;
                        else errno = EACCES;
                    }
                    SERVER_END_REQ;
                }
                if (ret == -1 && errno != ENOTSUP)
                    WARN( "Failed to set extended attribute " SAMBA_XATTR_DOS_ATTRIB ". errno %d (%s)",
                          errno, strerror( errno ) );
                if (needs_close) close( fd );
            }
        }
        else if ((io->Information == FILE_OVERWRITTEN || io->Information == FILE_SUPERSEDED) &&
                 !(attributes & FILE_ATTRIBUTE_READONLY))
            replace_readonly_attribute( *handle, attributes | FILE_ATTRIBUTE_NORMAL );
    }
    else if (status == STATUS_TOO_MANY_OPENED_FILES)
    {
        static int once;
        if (!once++) ERR_(winediag)( "Too many open files, ulimit -n probably needs to be increased\n" );
    }

 done:
    free( unix_name );
    free( nt_name.Buffer );
    return io->Status = status;
}


/******************************************************************************
 *              NtOpenFile   (NTDLL.@)
 */
NTSTATUS WINAPI NtOpenFile( HANDLE *handle, ACCESS_MASK access, OBJECT_ATTRIBUTES *attr,
                            IO_STATUS_BLOCK *io, ULONG sharing, ULONG options )
{
    return NtCreateFile( handle, access, attr, io, NULL, 0, sharing, FILE_OPEN, options, NULL, 0 );
}


/******************************************************************************
 *		NtCreateMailslotFile    (NTDLL.@)
 */
NTSTATUS WINAPI NtCreateMailslotFile( HANDLE *handle, ULONG access, OBJECT_ATTRIBUTES *attr,
                                      IO_STATUS_BLOCK *io, ULONG options, ULONG quota, ULONG msg_size,
                                      LARGE_INTEGER *timeout )
{
    unsigned int status;
    data_size_t len;
    struct object_attributes *objattr;

    TRACE( "%p %08x %p %p %08x %08x %08x %p\n",
           handle, access, attr, io, options, quota, msg_size, timeout );

    *handle = 0;
    if (!attr) return STATUS_INVALID_PARAMETER;
    if ((status = wine_server_alloc_object_attributes( attr, &objattr, &len ))) return status;

    SERVER_START_REQ( create_mailslot )
    {
        req->access       = access;
        req->options      = options;
        req->max_msgsize  = msg_size;
        req->read_timeout = timeout ? timeout->QuadPart : -1;
        wine_server_add_data( req, objattr, len );
        if (!(status = wine_server_call( req ))) *handle = wine_server_ptr_handle( reply->handle );
    }
    SERVER_END_REQ;

    free( objattr );
    return status;
}


/******************************************************************
 *		NtCreateNamedPipeFile    (NTDLL.@)
 */
NTSTATUS WINAPI NtCreateNamedPipeFile( HANDLE *handle, ULONG access, OBJECT_ATTRIBUTES *attr,
                                       IO_STATUS_BLOCK *io, ULONG sharing, ULONG dispo, ULONG options,
                                       ULONG pipe_type, ULONG read_mode, ULONG completion_mode,
                                       ULONG max_inst, ULONG inbound_quota, ULONG outbound_quota,
                                       LARGE_INTEGER *timeout )
{
    unsigned int status;
    data_size_t len;
    struct object_attributes *objattr;

    *handle = 0;
    if (!attr) return STATUS_INVALID_PARAMETER;

    TRACE( "(%p %x %s %p %x %d %x %d %d %d %d %d %d %p)\n",
           handle, access, debugstr_us(attr->ObjectName), io, sharing, dispo,
           options, pipe_type, read_mode, completion_mode, max_inst,
           inbound_quota, outbound_quota, timeout );

    /* assume we only get relative timeout */
    if (timeout && timeout->QuadPart > 0) FIXME( "Wrong time %s\n", wine_dbgstr_longlong(timeout->QuadPart) );

    if ((status = wine_server_alloc_object_attributes( attr, &objattr, &len ))) return status;

    SERVER_START_REQ( create_named_pipe )
    {
        req->access  = access;
        req->options = options;
        req->sharing = sharing;
        req->flags =
            (pipe_type ? NAMED_PIPE_MESSAGE_STREAM_WRITE   : 0) |
            (read_mode ? NAMED_PIPE_MESSAGE_STREAM_READ    : 0) |
            (completion_mode ? NAMED_PIPE_NONBLOCKING_MODE : 0);
        req->disposition  = dispo;
        req->maxinstances = max_inst;
        req->outsize = outbound_quota;
        req->insize  = inbound_quota;
        req->timeout = timeout ? timeout->QuadPart : 0ULL;
        wine_server_add_data( req, objattr, len );
        if (!(status = wine_server_call( req )))
        {
            *handle = wine_server_ptr_handle( reply->handle );
            io->Information = reply->created ? FILE_CREATED : FILE_OPENED;
        }
    }
    SERVER_END_REQ;

    free( objattr );
    return io->Status = status;
}


/******************************************************************
 *              NtDeleteFile   (NTDLL.@)
 */
NTSTATUS WINAPI NtDeleteFile( OBJECT_ATTRIBUTES *attr )
{
    HANDLE handle;
    NTSTATUS status;
    char *unix_name;
    UNICODE_STRING nt_name;
    OBJECT_ATTRIBUTES new_attr = *attr;

    if (!(status = get_nt_and_unix_names( &new_attr, &nt_name, &unix_name, FILE_OPEN, FALSE )))
    {
        if (!(status = open_unix_file( &handle, unix_name, GENERIC_READ | GENERIC_WRITE | DELETE, &new_attr,
                                       0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN,
                                       FILE_DELETE_ON_CLOSE, NULL, 0 )))
            NtClose( handle );
    }
    free( unix_name );
    free( nt_name.Buffer );
    return status;
}


/******************************************************************************
 *              NtQueryFullAttributesFile   (NTDLL.@)
 */
NTSTATUS WINAPI NtQueryFullAttributesFile( const OBJECT_ATTRIBUTES *attr,
                                           FILE_NETWORK_OPEN_INFORMATION *info )
{
    char *unix_name;
    unsigned int status;
    UNICODE_STRING nt_name;
    OBJECT_ATTRIBUTES new_attr = *attr;
    HANDLE file;

    status = get_nt_and_unix_names( &new_attr, &nt_name, &unix_name, FILE_OPEN, TRUE );
    if (status == STATUS_BAD_DEVICE_TYPE &&
        !(status = server_open_file_object( &file, 0, &new_attr, 0, 0 )))
    {
        NtClose( file );
        status = STATUS_INVALID_INFO_CLASS;
    }

    if (!status)
    {
        ULONG attributes;
        struct stat st;

        /* This caller has a normal Unix path, not a directory cache fd. */
        if (get_file_info( AT_FDCWD, unix_name, &st, &attributes, NULL ) == -1)
            status = errno_to_status( errno );
        else if (!S_ISREG(st.st_mode) && !S_ISDIR(st.st_mode))
            status = STATUS_INVALID_INFO_CLASS;
        else
            fill_file_info( &st, attributes, info, FileNetworkOpenInformation );
    }
    else WARN( "%s not found (%x)\n", debugstr_us(attr->ObjectName), status );
    free( unix_name );
    free( nt_name.Buffer );
    return status;
}


/******************************************************************************
 *              NtQueryAttributesFile   (NTDLL.@)
 */
NTSTATUS WINAPI NtQueryAttributesFile( const OBJECT_ATTRIBUTES *attr, FILE_BASIC_INFORMATION *info )
{
    char *unix_name;
    unsigned int status;
    UNICODE_STRING nt_name;
    OBJECT_ATTRIBUTES new_attr = *attr;

    if (!(status = get_nt_and_unix_names( &new_attr, &nt_name, &unix_name, FILE_OPEN, TRUE )))
    {
        ULONG attributes;
        struct stat st;

        /* This caller has a normal Unix path, not a directory cache fd. */
        if (get_file_info( AT_FDCWD, unix_name, &st, &attributes, NULL ) == -1)
            status = errno_to_status( errno );
        else if (!S_ISREG(st.st_mode) && !S_ISDIR(st.st_mode))
            status = STATUS_INVALID_INFO_CLASS;
        else
            status = fill_file_info( &st, attributes, info, FileBasicInformation );
    }
    else WARN( "%s not found (%x)\n", debugstr_us(attr->ObjectName), status );
    free( unix_name );
    free( nt_name.Buffer );
    return status;
}


/******************************************************************************
 *              NtQueryInformationFile   (NTDLL.@)
 */
NTSTATUS WINAPI NtQueryInformationFile( HANDLE handle, IO_STATUS_BLOCK *io,
                                        void *ptr, ULONG len, FILE_INFORMATION_CLASS class )
{
    static const size_t info_sizes[FileMaximumInformation] =
    {
        0,
        sizeof(FILE_DIRECTORY_INFORMATION),            /* FileDirectoryInformation */
        sizeof(FILE_FULL_DIRECTORY_INFORMATION),       /* FileFullDirectoryInformation */
        sizeof(FILE_BOTH_DIRECTORY_INFORMATION),       /* FileBothDirectoryInformation */
        sizeof(FILE_BASIC_INFORMATION),                /* FileBasicInformation */
        sizeof(FILE_STANDARD_INFORMATION),             /* FileStandardInformation */
        sizeof(FILE_INTERNAL_INFORMATION),             /* FileInternalInformation */
        sizeof(FILE_EA_INFORMATION),                   /* FileEaInformation */
        0,                                             /* FileAccessInformation */
        sizeof(FILE_NAME_INFORMATION),                 /* FileNameInformation */
        sizeof(FILE_RENAME_INFORMATION)-sizeof(WCHAR), /* FileRenameInformation */
        0,                                             /* FileLinkInformation */
        sizeof(FILE_NAMES_INFORMATION)-sizeof(WCHAR),  /* FileNamesInformation */
        sizeof(FILE_DISPOSITION_INFORMATION),          /* FileDispositionInformation */
        sizeof(FILE_POSITION_INFORMATION),             /* FilePositionInformation */
        sizeof(FILE_FULL_EA_INFORMATION),              /* FileFullEaInformation */
        0,                                             /* FileModeInformation */
        sizeof(FILE_ALIGNMENT_INFORMATION),            /* FileAlignmentInformation */
        sizeof(FILE_ALL_INFORMATION),                  /* FileAllInformation */
        sizeof(FILE_ALLOCATION_INFORMATION),           /* FileAllocationInformation */
        sizeof(FILE_END_OF_FILE_INFORMATION),          /* FileEndOfFileInformation */
        0,                                             /* FileAlternateNameInformation */
        sizeof(FILE_STREAM_INFORMATION)-sizeof(WCHAR), /* FileStreamInformation */
        sizeof(FILE_PIPE_INFORMATION),                 /* FilePipeInformation */
        sizeof(FILE_PIPE_LOCAL_INFORMATION),           /* FilePipeLocalInformation */
        0,                                             /* FilePipeRemoteInformation */
        sizeof(FILE_MAILSLOT_QUERY_INFORMATION),       /* FileMailslotQueryInformation */
        0,                                             /* FileMailslotSetInformation */
        0,                                             /* FileCompressionInformation */
        0,                                             /* FileObjectIdInformation */
        0,                                             /* FileCompletionInformation */
        0,                                             /* FileMoveClusterInformation */
        0,                                             /* FileQuotaInformation */
        0,                                             /* FileReparsePointInformation */
        sizeof(FILE_NETWORK_OPEN_INFORMATION),         /* FileNetworkOpenInformation */
        sizeof(FILE_ATTRIBUTE_TAG_INFORMATION),        /* FileAttributeTagInformation */
        0,                                             /* FileTrackingInformation */
        0,                                             /* FileIdBothDirectoryInformation */
        0,                                             /* FileIdFullDirectoryInformation */
        0,                                             /* FileValidDataLengthInformation */
        0,                                             /* FileShortNameInformation */
        0,                                             /* FileIoCompletionNotificationInformation, */
        0,                                             /* FileIoStatusBlockRangeInformation */
        0,                                             /* FileIoPriorityHintInformation */
        0,                                             /* FileSfioReserveInformation */
        0,                                             /* FileSfioVolumeInformation */
        0,                                             /* FileHardLinkInformation */
        0,                                             /* FileProcessIdsUsingFileInformation */
        0,                                             /* FileNormalizedNameInformation */
        0,                                             /* FileNetworkPhysicalNameInformation */
        0,                                             /* FileIdGlobalTxDirectoryInformation */
        0,                                             /* FileIsRemoteDeviceInformation */
        0,                                             /* FileAttributeCacheInformation */
        0,                                             /* FileNumaNodeInformation */
        0,                                             /* FileStandardLinkInformation */
        0,                                             /* FileRemoteProtocolInformation */
        0,                                             /* FileRenameInformationBypassAccessCheck */
        0,                                             /* FileLinkInformationBypassAccessCheck */
        0,                                             /* FileVolumeNameInformation */
        sizeof(FILE_ID_INFORMATION),                   /* FileIdInformation */
        0,                                             /* FileIdExtdDirectoryInformation */
        0,                                             /* FileReplaceCompletionInformation */
        0,                                             /* FileHardLinkFullIdInformation */
        0,                                             /* FileIdExtdBothDirectoryInformation */
        0,                                             /* FileDispositionInformationEx */
        0,                                             /* FileRenameInformationEx */
        0,                                             /* FileRenameInformationExBypassAccessCheck */
        0,                                             /* FileDesiredStorageClassInformation */
        sizeof(FILE_STAT_INFORMATION),                 /* FileStatInformation */
        0,                                             /* FileMemoryPartitionInformation */
        0,                                             /* FileStatLxInformation */
        0,                                             /* FileCaseSensitiveInformation */
        0,                                             /* FileLinkInformationEx */
        0,                                             /* FileLinkInformationExBypassAccessCheck */
        0,                                             /* FileStorageReserveIdInformation */
        0,                                             /* FileCaseSensitiveInformationForceAccessCheck */
        0,                                             /* FileKnownFolderInformation */
    };

    struct stat st;
    int fd, needs_close = FALSE;
    ULONG attr;
    unsigned int reparse_tag;
    unsigned int options;
    unsigned int status;

    TRACE( "(%p,%p,%p,0x%08x,0x%08x)\n", handle, io, ptr, len, class);

    io->Information = 0;

    if (class == WineFileUnixNameInformation)
        return server_get_file_info( handle, io, ptr, len, class );
    if (class <= 0 || class >= FileMaximumInformation)
        return io->Status = STATUS_INVALID_INFO_CLASS;
    if (!info_sizes[class])
        return server_get_file_info( handle, io, ptr, len, class );
    if (len < info_sizes[class])
        return io->Status = STATUS_INFO_LENGTH_MISMATCH;

    if ((status = server_get_unix_fd( handle, 0, &fd, &needs_close, NULL, &options )))
    {
        if (status != STATUS_BAD_DEVICE_TYPE) return io->Status = status;
        return server_get_file_info( handle, io, ptr, len, class );
    }

    switch (class)
    {
    case FileBasicInformation:
        if (fd_get_file_info( handle, fd, options, &st, &attr, NULL ) == -1)
            status = errno_to_status( errno );
        else if (!S_ISREG(st.st_mode) && !S_ISDIR(st.st_mode))
            status = STATUS_INVALID_INFO_CLASS;
        else
            fill_file_info( &st, attr, ptr, class );
        break;
    case FileStandardInformation:
        {
            FILE_STANDARD_INFORMATION *info = ptr;

            if (fd_get_file_info( handle, fd, options, &st, &attr, NULL ) == -1)
                status = errno_to_status( errno );
            else
            {
                fill_file_info( &st, attr, info, class );
                info->DeletePending = FALSE; /* FIXME */
            }
        }
        break;
    case FilePositionInformation:
        {
            FILE_POSITION_INFORMATION *info = ptr;
            off_t res = lseek( fd, 0, SEEK_CUR );
            if (res == (off_t)-1) status = errno_to_status( errno );
            else info->CurrentByteOffset.QuadPart = res;
        }
        break;
    case FileInternalInformation:
        if (fd_get_file_info( handle, fd, options, &st, &attr, NULL ) == -1)
            status = errno_to_status( errno );
        else
            fill_file_info( &st, attr, ptr, class );
        break;
    case FileEaInformation:
        {
            FILE_EA_INFORMATION *info = ptr;
            info->EaSize = 0;
        }
        break;
    case FileEndOfFileInformation:
        if (fd_get_file_info( handle, fd, options, &st, &attr, NULL ) == -1)
            status = errno_to_status( errno );
        else
            fill_file_info( &st, attr, ptr, class );
        break;
    case FileAllInformation:
        {
            FILE_ALL_INFORMATION *info = ptr;

            if (fd_get_file_info( handle, fd, options, &st, &attr, NULL ) == -1)
                status = errno_to_status( errno );
            else
            {
                LONG name_len = len - FIELD_OFFSET(FILE_ALL_INFORMATION, NameInformation.FileName);

                fill_file_info( &st, attr, info, FileAllInformation );
                info->StandardInformation.DeletePending = FALSE; /* FIXME */
                info->EaInformation.EaSize = 0;
                info->AccessInformation.AccessFlags = 0;  /* FIXME */
                info->PositionInformation.CurrentByteOffset.QuadPart = lseek( fd, 0, SEEK_CUR );
                info->ModeInformation.Mode = 0;  /* FIXME */
                info->AlignmentInformation.AlignmentRequirement = 1;  /* FIXME */
                status = server_get_name_info( handle, &info->NameInformation, &name_len );
                io->Information = FIELD_OFFSET(FILE_ALL_INFORMATION, NameInformation.FileName) + name_len;
            }
        }
        break;
    case FileNameInformation:
        {
            LONG name_len = len - FIELD_OFFSET(FILE_NAME_INFORMATION, FileName);
            status = server_get_name_info( handle, ptr, &name_len );
            io->Information = offsetof( FILE_NAME_INFORMATION, FileName ) + name_len;
        }
        break;
    case FileNetworkOpenInformation:
        if (fd_get_file_info( handle, fd, options, &st, &attr, NULL ) == -1)
            status = errno_to_status( errno );
        else
            fill_file_info( &st, attr, ptr, FileNetworkOpenInformation );
        break;
    case FileIdInformation:
        if (fd_get_file_info( handle, fd, options, &st, &attr, NULL ) == -1)
            status = errno_to_status( errno );
        else
        {
            struct mountmgr_unix_drive drive;
            FILE_ID_INFORMATION *info = ptr;

            info->VolumeSerialNumber = 0;
            if (!get_mountmgr_fs_info( handle, fd, &drive, sizeof(drive) ))
                info->VolumeSerialNumber = drive.serial;
            memset( &info->FileId, 0, sizeof(info->FileId) );
            *(ULONGLONG *)&info->FileId = st.st_ino;
        }
        break;
    case FileAttributeTagInformation:
        if (fd_get_file_info( handle, fd, options, &st, &attr, &reparse_tag ) == -1)
            status = errno_to_status( errno );
        else
        {
            FILE_ATTRIBUTE_TAG_INFORMATION *info = ptr;
            info->FileAttributes = attr;
            info->ReparseTag = reparse_tag;
        }
        break;
    case FileStatInformation:
        if (fd_get_file_info( handle, fd, options, &st, &attr, &reparse_tag ) == -1)
            status = errno_to_status( errno );
        else if (!S_ISREG(st.st_mode) && !S_ISDIR(st.st_mode))
            status = STATUS_INVALID_INFO_CLASS;
        else
        {
            FILE_STAT_INFORMATION *info = ptr;
            FILE_BASIC_INFORMATION basic;
            FILE_STANDARD_INFORMATION std;

            fill_file_info( &st, attr, &basic, FileBasicInformation );
            fill_file_info( &st, attr, &std, FileStandardInformation );

            info->FileId.QuadPart = st.st_ino;
            info->CreationTime   = basic.CreationTime;
            info->LastAccessTime = basic.LastAccessTime;
            info->LastWriteTime  = basic.LastWriteTime;
            info->ChangeTime     = basic.ChangeTime;
            info->AllocationSize = std.AllocationSize;
            info->EndOfFile      = std.EndOfFile;
            info->FileAttributes = attr;
            info->ReparseTag     = reparse_tag;
            info->NumberOfLinks  = std.NumberOfLinks;
            info->EffectiveAccess = FILE_ALL_ACCESS; /* FIXME */
        }
        break;
    default:
        FIXME("Unsupported class (%d)\n", class);
        status = STATUS_NOT_IMPLEMENTED;
        break;
    }
    if (needs_close) close( fd );
    if (status == STATUS_SUCCESS && !io->Information) io->Information = info_sizes[class];
    return io->Status = status;
}


static NTSTATUS server_set_file_info( HANDLE handle, IO_STATUS_BLOCK *io,
                                      void *ptr, ULONG len, FILE_INFORMATION_CLASS class );


/******************************************************************************
 *              NtSetInformationFile   (NTDLL.@)
 */
NTSTATUS WINAPI NtSetInformationFile( HANDLE handle, IO_STATUS_BLOCK *io,
                                      void *ptr, ULONG len, FILE_INFORMATION_CLASS class )
{
    int fd, needs_close = 0;
    unsigned int status = STATUS_SUCCESS;
    unsigned int access = (class == FileValidDataLengthInformation) ? FILE_WRITE_DATA : 0;

    TRACE( "(%p,%p,%p,0x%08x,0x%08x)\n", handle, io, ptr, len, class );

    if (class != FileCompletionInformation &&
        (status = server_get_unix_fd( handle, access, &fd, &needs_close, NULL, NULL )))
    {
        if (status != STATUS_BAD_DEVICE_TYPE) return io->Status = status;
        return server_set_file_info( handle, io, ptr, len, class );
    }

    switch (class)
    {
    case FileBasicInformation:
        if (len >= sizeof(FILE_BASIC_INFORMATION))
        {
            const FILE_BASIC_INFORMATION *info = ptr;
            LARGE_INTEGER mtime, atime;
            char *unix_name;

            if (server_get_unix_name( handle, &unix_name )) unix_name = NULL;

            mtime.QuadPart = info->LastWriteTime.QuadPart == -1 ? 0 : info->LastWriteTime.QuadPart;
            atime.QuadPart = info->LastAccessTime.QuadPart == -1 ? 0 : info->LastAccessTime.QuadPart;

            if (atime.QuadPart || mtime.QuadPart)
                status = set_file_times( fd, &mtime, &atime );

            if (status == STATUS_SUCCESS)
                status = fd_set_file_info( fd, info->FileAttributes,
                                           unix_name && is_hidden_file( unix_name ));

            /* WineExplorer BXSRV-25: a file that an elevated program made in the machine root is not this uid's. The
             * server, which made it, sets both for an elevated program and refuses anybody else */
            if (status == STATUS_ACCESS_DENIED && sysrun_client_is_system())
            {
                SERVER_START_REQ( set_owned_file_info )
                {
                    req->handle      = wine_server_obj_handle( handle );
                    req->attributes  = info->FileAttributes;
                    req->atime       = atime.QuadPart;
                    req->mtime       = mtime.QuadPart;
                    req->force_xattr = unix_name && is_hidden_file( unix_name );
                    status = wine_server_call( req );
                }
                SERVER_END_REQ;
            }

            free( unix_name );
        }
        else status = STATUS_INVALID_PARAMETER_3;
        break;

    case FilePositionInformation:
        if (len >= sizeof(FILE_POSITION_INFORMATION))
        {
            const FILE_POSITION_INFORMATION *info = ptr;

            if (lseek( fd, info->CurrentByteOffset.QuadPart, SEEK_SET ) == (off_t)-1)
                status = errno_to_status( errno );
        }
        else status = STATUS_INVALID_PARAMETER_3;
        break;

    case FileCompletionInformation:
        if (len >= sizeof(FILE_COMPLETION_INFORMATION))
        {
            FILE_COMPLETION_INFORMATION *info = ptr;

            SERVER_START_REQ( set_completion_info )
            {
                req->handle   = wine_server_obj_handle( handle );
                req->chandle  = wine_server_obj_handle( info->CompletionPort );
                req->ckey     = info->CompletionKey;
                status = wine_server_call( req );
            }
            SERVER_END_REQ;
        }
        else status = STATUS_INVALID_PARAMETER_3;
        break;

    case FileIoPriorityHintInformation:
        if (len >= sizeof(FILE_IO_PRIORITY_HINT_INFO))
        {
            FILE_IO_PRIORITY_HINT_INFO *info = ptr;
            if (info->PriorityHint < MaximumIoPriorityHintType)
                TRACE( "ignoring FileIoPriorityHintInformation %u\n", info->PriorityHint );
            else
                status = STATUS_INVALID_PARAMETER;
        }
        else status = STATUS_INFO_LENGTH_MISMATCH;
        break;

    case FileAllInformation:
        status = STATUS_INVALID_INFO_CLASS;
        break;

    case FileValidDataLengthInformation:
        if (len >= sizeof(FILE_VALID_DATA_LENGTH_INFORMATION))
        {
            struct stat st;
            const FILE_VALID_DATA_LENGTH_INFORMATION *info = ptr;

            if (fstat( fd, &st ) == -1) status = errno_to_status( errno );
            else if (info->ValidDataLength.QuadPart <= 0 || (off_t)info->ValidDataLength.QuadPart > st.st_size)
                status = STATUS_INVALID_PARAMETER;
            else
            {
#ifdef HAVE_POSIX_FALLOCATE
                int err;
                if ((err = posix_fallocate( fd, 0, (off_t)info->ValidDataLength.QuadPart )) != 0)
                {
                    if (err == EOPNOTSUPP) WARN( "posix_fallocate not supported on this filesystem\n" );
                    else status = errno_to_status( err );
                }
#else
                WARN( "setting valid data length not supported\n" );
#endif
            }
        }
        else status = STATUS_INVALID_PARAMETER_3;
        break;

    case FileDispositionInformation:
        if (len >= sizeof(FILE_DISPOSITION_INFORMATION))
        {
            FILE_DISPOSITION_INFORMATION *info = ptr;

            SERVER_START_REQ( set_fd_disp_info )
            {
                req->handle   = wine_server_obj_handle( handle );
                req->flags    = info->DoDeleteFile ? FILE_DISPOSITION_DELETE : FILE_DISPOSITION_DO_NOT_DELETE;
                status = wine_server_call( req );
            }
            SERVER_END_REQ;
        }
        else status = STATUS_INVALID_PARAMETER_3;
        break;

    case FileDispositionInformationEx:
        if (len >= sizeof(FILE_DISPOSITION_INFORMATION_EX))
        {
            FILE_DISPOSITION_INFORMATION_EX *info = ptr;

            if (info->Flags & FILE_DISPOSITION_FORCE_IMAGE_SECTION_CHECK)
                FIXME( "FILE_DISPOSITION_FORCE_IMAGE_SECTION_CHECK not supported\n" );

            SERVER_START_REQ( set_fd_disp_info )
            {
                req->handle   = wine_server_obj_handle( handle );
                req->flags    = info->Flags;
                status = wine_server_call( req );
            }
            SERVER_END_REQ;
        }
        else status = STATUS_INVALID_PARAMETER_3;
        break;

    case FileRenameInformation:
    case FileRenameInformationEx:
        if (len >= sizeof(FILE_RENAME_INFORMATION))
        {
            FILE_RENAME_INFORMATION *info = ptr;
            unsigned int flags;
            UNICODE_STRING name_str, nt_name;
            OBJECT_ATTRIBUTES attr;
            char *unix_name;

            if (class == FileRenameInformation)
                flags = info->ReplaceIfExists ? FILE_RENAME_REPLACE_IF_EXISTS : 0;
            else
                flags = info->Flags;

            if (flags & ~(FILE_RENAME_REPLACE_IF_EXISTS | FILE_RENAME_IGNORE_READONLY_ATTRIBUTE))
                FIXME( "unsupported flags: %#x\n", flags );

            name_str.Buffer = info->FileName;
            name_str.Length = info->FileNameLength;
            name_str.MaximumLength = info->FileNameLength + sizeof(WCHAR);
            InitializeObjectAttributes( &attr, &name_str, OBJ_CASE_INSENSITIVE, info->RootDirectory, NULL );
            status = get_nt_and_unix_names( &attr, &nt_name, &unix_name, FILE_OPEN_IF, TRUE );
            /* a folder in the root of C: that all users share stays there with its new name */
            if (status == STATUS_NO_SUCH_FILE && sysrun_shared_prefix && is_shared_folder( handle )) use_shared_drive_c( &unix_name );
            if (status == STATUS_SUCCESS || status == STATUS_NO_SUCH_FILE)
            {
                SERVER_START_REQ( set_fd_name_info )
                {
                    req->handle   = wine_server_obj_handle( handle );
                    req->rootdir  = wine_server_obj_handle( attr.RootDirectory );
                    req->namelen  = attr.ObjectName->Length;
                    req->link     = FALSE;
                    req->flags    = flags;
                    wine_server_add_data( req, attr.ObjectName->Buffer, attr.ObjectName->Length );
                    wine_server_add_data( req, unix_name, strlen(unix_name) );
                    status = wine_server_call( req );
                }
                SERVER_END_REQ;

            }
            free( unix_name );
            free( nt_name.Buffer );
        }
        else status = STATUS_INVALID_PARAMETER_3;
        break;

    case FileLinkInformation:
    case FileLinkInformationEx:
        if (len >= sizeof(FILE_LINK_INFORMATION))
        {
            FILE_LINK_INFORMATION *info = ptr;
            unsigned int flags;
            UNICODE_STRING name_str, nt_name;
            OBJECT_ATTRIBUTES attr;
            char *unix_name;

            if (class == FileLinkInformation)
                flags = info->ReplaceIfExists ? FILE_LINK_REPLACE_IF_EXISTS : 0;
            else
                flags = info->Flags;

            if (flags & ~(FILE_LINK_REPLACE_IF_EXISTS | FILE_LINK_IGNORE_READONLY_ATTRIBUTE))
                FIXME( "unsupported flags: %#x\n", flags );

            name_str.Buffer = info->FileName;
            name_str.Length = info->FileNameLength;
            name_str.MaximumLength = info->FileNameLength + sizeof(WCHAR);
            InitializeObjectAttributes( &attr, &name_str, OBJ_CASE_INSENSITIVE, info->RootDirectory, NULL );
            status = get_nt_and_unix_names( &attr, &nt_name, &unix_name, FILE_OPEN_IF, TRUE );
            if (status == STATUS_SUCCESS || status == STATUS_NO_SUCH_FILE)
            {
                SERVER_START_REQ( set_fd_name_info )
                {
                    req->handle   = wine_server_obj_handle( handle );
                    req->rootdir  = wine_server_obj_handle( attr.RootDirectory );
                    req->namelen  = attr.ObjectName->Length;
                    req->link     = TRUE;
                    req->flags    = flags;
                    wine_server_add_data( req, attr.ObjectName->Buffer, attr.ObjectName->Length );
                    wine_server_add_data( req, unix_name, strlen(unix_name) );
                    status  = wine_server_call( req );
                }
                SERVER_END_REQ;

            }
            free( unix_name );
            free( nt_name.Buffer );
        }
        else status = STATUS_INVALID_PARAMETER_3;
        break;

    default:
        if (needs_close) close( fd );
        return server_set_file_info( handle, io, ptr, len, class );
    }

    if (needs_close) close( fd );
    io->Information = 0;
    return io->Status = status;
}


/***********************************************************************
 *                  Asynchronous file I/O                              *
 */

struct async_fileio_read
{
    struct async_fileio io;
    HANDLE              handle;
    char               *buffer;
    unsigned int        already;
    unsigned int        count;
    BOOL                avail_mode;
};

struct async_fileio_write
{
    struct async_fileio io;
    HANDLE              handle;
    const char         *buffer;
    unsigned int        already;
    unsigned int        count;
};

struct async_fileio_read_changes
{
    struct async_fileio io;
    HANDLE              handle;
    void               *buffer;
    ULONG               buffer_size;
    ULONG               data_size;
    char                data[1];
};

struct async_irp
{
    struct async_fileio io;
    void               *buffer;   /* buffer for output */
    ULONG               size;     /* size of buffer */
};

struct async_scsi_pass_through_direct
{
    struct async_fileio io;
    const void         *orig_input;
    void               *orig_output;
    void               *buffer;
    ULONG               size;
};

static struct async_fileio *fileio_freelist;

void release_fileio( struct async_fileio *io )
{
    for (;;)
    {
        struct async_fileio *next = fileio_freelist;
        io->next = next;
        if (InterlockedCompareExchangePointer( (void **)&fileio_freelist, io, next ) == next) return;
    }
}

struct async_fileio *alloc_fileio( DWORD size, async_callback_t callback )
{
    /* first free remaining previous fileinfos */
    struct async_fileio *io = InterlockedExchangePointer( (void **)&fileio_freelist, NULL );

    while (io)
    {
        struct async_fileio *next = io->next;
        free( io );
        io = next;
    }

    if ((io = malloc( size )))
        io->callback = callback;
    return io;
}

/* callback for irp async I/O completion */
static BOOL irp_completion( void *user, ULONG_PTR *info, unsigned int *status )
{
    struct async_irp *async = user;

    if (*status == STATUS_ALERTED)
    {
        SERVER_START_REQ( get_async_result )
        {
            req->user_arg = wine_server_client_ptr( async );
            wine_server_set_reply( req, async->buffer, async->size );
            *status = virtual_locked_server_call( req );
        }
        SERVER_END_REQ;
    }
    release_fileio( &async->io );
    return TRUE;
}

typedef struct _SCSI_PASS_THROUGH32
{
    USHORT Length;
    UCHAR ScsiStatus;
    UCHAR PathId;
    UCHAR TargetId;
    UCHAR Lun;
    UCHAR CdbLength;
    UCHAR SenseInfoLength;
    UCHAR DataIn;
    ULONG DataTransferLength;
    ULONG TimeOutValue;
    ULONG DataBufferOffset;
    ULONG SenseInfoOffset;
    UCHAR Cdb[16];
} SCSI_PASS_THROUGH32;

typedef struct _SCSI_PASS_THROUGH_DIRECT32
{
    USHORT Length;
    UCHAR ScsiStatus;
    UCHAR PathId;
    UCHAR TargetId;
    UCHAR Lun;
    UCHAR CdbLength;
    UCHAR SenseInfoLength;
    UCHAR DataIn;
    ULONG DataTransferLength;
    ULONG TimeOutValue;
    ULONG DataBuffer;
    ULONG SenseInfoOffset;
    UCHAR Cdb[16];
} SCSI_PASS_THROUGH_DIRECT32;

/* special callback for IOCTL_SCSI_PASS_THROUGH_DIRECT irp completion */
static BOOL scsi_pass_through_direct_completion( void *user, ULONG_PTR *info, unsigned int *status )
{
    struct async_scsi_pass_through_direct *async = user;

    if (*status == STATUS_ALERTED)
    {
        SERVER_START_REQ( get_async_result )
        {
            req->user_arg = wine_server_client_ptr( async );
            wine_server_set_reply( req, async->buffer, async->size );
            *status = wine_server_call( req );
        }
        SERVER_END_REQ;

        if (!NT_ERROR(*status))
        {
            if (in_wow64_call())
            {
                const SCSI_PASS_THROUGH_DIRECT32 *orig_input = async->orig_input;
                SCSI_PASS_THROUGH_DIRECT32 *orig_output = async->orig_output;
                const SCSI_PASS_THROUGH32 *output = async->buffer;
                ULONG sense_offset = orig_input->SenseInfoOffset;
                ULONG data_buffer = orig_input->DataBuffer;

                memcpy( orig_output, output, sizeof(*orig_output) );
                orig_output->SenseInfoOffset = sense_offset;
                memcpy( (char *)orig_output + sense_offset, output + 1, output->SenseInfoLength );
                orig_output->DataBuffer = data_buffer;
                memcpy( UlongToPtr( data_buffer ), (char *)output + output->DataBufferOffset, output->DataTransferLength );
                if (orig_output->SenseInfoLength)
                    *info = orig_output->SenseInfoOffset + orig_output->SenseInfoLength;
                else
                    *info = sizeof(*orig_output);
            }
            else
            {
                const SCSI_PASS_THROUGH_DIRECT *orig_input = async->orig_input;
                SCSI_PASS_THROUGH_DIRECT *orig_output = async->orig_output;
                const SCSI_PASS_THROUGH *output = async->buffer;
                ULONG sense_offset = orig_input->SenseInfoOffset;
                void *data_buffer = orig_input->DataBuffer;

                memcpy( orig_output, output, sizeof(*orig_output) );
                orig_output->SenseInfoOffset = sense_offset;
                memcpy( (char *)orig_output + sense_offset, output + 1, output->SenseInfoLength );
                orig_output->DataBuffer = data_buffer;
                memcpy( data_buffer, (char *)output + output->DataBufferOffset, output->DataTransferLength );
                if (orig_output->SenseInfoLength)
                    *info = orig_output->SenseInfoOffset + orig_output->SenseInfoLength;
                else
                    *info = sizeof(*orig_output);
            }
        }
    }

    release_fileio( &async->io );
    return TRUE;
}

static BOOL async_read_proc( void *user, ULONG_PTR *info, unsigned int *status )
{
    struct async_fileio_read *fileio = user;
    int fd, needs_close, result;

    switch (*status)
    {
    case STATUS_ALERTED: /* got some new data */
        /* check to see if the data is ready (non-blocking) */
        if ((*status = server_get_unix_fd( fileio->handle, FILE_READ_DATA, &fd,
                                          &needs_close, NULL, NULL )))
            break;

        result = virtual_locked_read(fd, &fileio->buffer[fileio->already], fileio->count-fileio->already);
        if (needs_close) close( fd );

        if (result < 0)
        {
            if (errno == EAGAIN || errno == EINTR)
                return FALSE;

            /* check to see if the transfer is complete */
            *status = errno_to_status( errno );
        }
        else if (result == 0)
        {
            *status = fileio->already ? STATUS_SUCCESS : STATUS_PIPE_BROKEN;
        }
        else
        {
            fileio->already += result;

            if (fileio->already < fileio->count && !fileio->avail_mode)
                return FALSE;

            *status = STATUS_SUCCESS;
        }
        break;

    case STATUS_TIMEOUT:
    case STATUS_IO_TIMEOUT:
        if (fileio->already) *status = STATUS_SUCCESS;
        break;
    }

    *info = fileio->already;
    release_fileio( &fileio->io );
    return TRUE;
}

static BOOL async_write_proc( void *user, ULONG_PTR *info, unsigned int *status )
{
    struct async_fileio_write *fileio = user;
    int result, fd, needs_close;
    enum server_fd_type type;

    switch (*status)
    {
    case STATUS_ALERTED:
        /* write some data (non-blocking) */
        if ((*status = server_get_unix_fd( fileio->handle, FILE_WRITE_DATA, &fd,
                                          &needs_close, &type, NULL )))
            break;

        result = write( fd, &fileio->buffer[fileio->already], fileio->count - fileio->already );

        if (needs_close) close( fd );

        if (result < 0)
        {
            if (errno == EAGAIN || errno == EINTR) return FALSE;
            *status = errno_to_status( errno );
        }
        else
        {
            fileio->already += result;
            if (fileio->already < fileio->count) return FALSE;
            *status = STATUS_SUCCESS;
        }
        break;

    case STATUS_TIMEOUT:
    case STATUS_IO_TIMEOUT:
        if (fileio->already) *status = STATUS_SUCCESS;
        break;
    }

    *info = fileio->already;
    release_fileio( &fileio->io );
    return TRUE;
}

static void set_sync_iosb( IO_STATUS_BLOCK *io, NTSTATUS status, ULONG_PTR info, unsigned int options )
{
    if (in_wow64_call() && !(options & (FILE_SYNCHRONOUS_IO_ALERT | FILE_SYNCHRONOUS_IO_NONALERT)))
    {
        IO_STATUS_BLOCK32 *io32 = io->Pointer;

        io32->Status = status;
        io32->Information = info;
    }
    else
    {
        io->Status = status;
        io->Information = info;
    }
}


static unsigned int server_open_file_object( HANDLE *ret_handle, ACCESS_MASK access, OBJECT_ATTRIBUTES *attr,
                                             ULONG sharing, ULONG options )
{
    HANDLE handle, wait_handle;
    struct async_irp *async;
    unsigned int status;

    if (!(async = (struct async_irp *)alloc_fileio( sizeof(*async), irp_completion )))
        return STATUS_NO_MEMORY;

    SERVER_START_REQ( open_file_object )
    {
        req->access     = access;
        req->attributes = attr->Attributes;
        req->rootdir    = wine_server_obj_handle( attr->RootDirectory );
        req->sharing    = sharing;
        req->options    = options;
        req->async_user = wine_server_client_ptr( &async->io );
        if (attr->SecurityQualityOfService)
        {
            const SECURITY_QUALITY_OF_SERVICE *qos = attr->SecurityQualityOfService;
            req->sqos = OPEN_SQOS_PRESENT | (qos->ImpersonationLevel & OPEN_SQOS_LEVEL_MASK) |
                        (qos->ContextTrackingMode == SECURITY_DYNAMIC_TRACKING ? OPEN_SQOS_DYNAMIC : 0) |
                        (qos->EffectiveOnly ? OPEN_SQOS_EFFECTIVE : 0);
        }
        wine_server_add_data( req, attr->ObjectName->Buffer, attr->ObjectName->Length );
        status = wine_server_call( req );
        handle = wine_server_ptr_handle( reply->handle );
        wait_handle = wine_server_ptr_handle( reply->wait );
    }
    SERVER_END_REQ;

    if (wait_handle) status = wait_async( wait_handle, FALSE );
    if (status) NtClose( handle );
    else *ret_handle = handle;
    return status;
}


/* do a read call through the server */
static unsigned int server_read_file( HANDLE handle, HANDLE event, PIO_APC_ROUTINE apc, void *apc_context,
                                      IO_STATUS_BLOCK *io, void *buffer, ULONG size,
                                      LARGE_INTEGER *offset, ULONG *key )
{
    struct async_irp *async;
    unsigned int status;
    HANDLE wait_handle;
    ULONG options;

    if (!(async = (struct async_irp *)alloc_fileio( sizeof(*async), irp_completion )))
        return STATUS_NO_MEMORY;

    async->buffer  = buffer;
    async->size    = size;

    SERVER_START_REQ( read )
    {
        req->async = server_async( handle, &async->io, event, apc, apc_context, iosb_client_ptr(io) );
        req->pos   = offset ? offset->QuadPart : FILE_USE_FILE_POINTER_POSITION;
        wine_server_set_reply( req, buffer, size );
        status = virtual_locked_server_call( req );
        wait_handle = wine_server_ptr_handle( reply->wait );
        options     = reply->options;
        if (wait_handle && status != STATUS_PENDING)
            set_sync_iosb( io, status, wine_server_reply_size( reply ), options );
    }
    SERVER_END_REQ;

    if (status != STATUS_PENDING) free( async );

    if (wait_handle) status = wait_async( wait_handle, (options & FILE_SYNCHRONOUS_IO_ALERT) );
    return status;
}

/* do a write call through the server */
static unsigned int server_write_file( HANDLE handle, HANDLE event, PIO_APC_ROUTINE apc, void *apc_context,
                                       IO_STATUS_BLOCK *io, const void *buffer, ULONG size,
                                       LARGE_INTEGER *offset, ULONG *key )
{
    struct async_irp *async;
    unsigned int status;
    HANDLE wait_handle;
    ULONG options;

    if (!(async = (struct async_irp *)alloc_fileio( sizeof(*async), irp_completion )))
        return STATUS_NO_MEMORY;

    async->buffer  = NULL;
    async->size    = 0;

    SERVER_START_REQ( write )
    {
        req->async = server_async( handle, &async->io, event, apc, apc_context, iosb_client_ptr(io) );
        req->pos   = offset ? offset->QuadPart : FILE_USE_FILE_POINTER_POSITION;
        wine_server_add_data( req, buffer, size );
        status = wine_server_call( req );
        wait_handle = wine_server_ptr_handle( reply->wait );
        options     = reply->options;
        if (wait_handle && status != STATUS_PENDING)
            set_sync_iosb( io, status, reply->size, options );
    }
    SERVER_END_REQ;

    if (status != STATUS_PENDING) free( async );

    if (wait_handle) status = wait_async( wait_handle, (options & FILE_SYNCHRONOUS_IO_ALERT) );
    return status;
}


/* IOCTL_SCSI_PASS_THROUGH_DIRECT has a pointer in it, so we convert it to
 * IOCTL_SCSI_PASS_THROUGH */
static NTSTATUS ioctl_scsi_pass_through_direct( HANDLE handle, HANDLE event,
                                                PIO_APC_ROUTINE apc, void *apc_context,
                                                IO_STATUS_BLOCK *io,
                                                const void *in_buffer, UINT in_size,
                                                void *out_buffer, UINT out_size )
{
    struct async_scsi_pass_through_direct *async;
    struct async_fileio *fileio;
    unsigned int status;
    HANDLE wait_handle;
    ULONG options;

    if (!(fileio = alloc_fileio( sizeof(*async), scsi_pass_through_direct_completion )))
        return STATUS_NO_MEMORY;
    async = CONTAINING_RECORD( fileio, struct async_scsi_pass_through_direct, io );
    async->orig_input = in_buffer;
    async->orig_output = out_buffer;

    if (in_wow64_call())
    {
        const SCSI_PASS_THROUGH_DIRECT32 *in_direct = in_buffer;
        SCSI_PASS_THROUGH32 *input;

        async->size = sizeof(*input) + in_direct->DataTransferLength + in_direct->SenseInfoLength;
        if (!(input = malloc( async->size )))
        {
            free( fileio );
            return STATUS_NO_MEMORY;
        }
        async->buffer = input;

        /* The structures are bitwise identical except that the DataBuffer
         * member is a pointer instead of a ULONG_PTR. */
        memcpy( input, in_direct, sizeof(*input) );
        input->SenseInfoOffset = sizeof(*input);
        memcpy( input + 1, (char *)in_direct + in_direct->SenseInfoOffset, in_direct->SenseInfoLength );
        input->DataBufferOffset = sizeof(*input) + input->SenseInfoLength;
        memcpy( (char *)input + input->DataBufferOffset, UlongToPtr( in_direct->DataBuffer ), in_direct->DataTransferLength );
    }
    else
    {
        const SCSI_PASS_THROUGH_DIRECT *in_direct = in_buffer;
        SCSI_PASS_THROUGH *input;

        async->size = sizeof(*input) + in_direct->DataTransferLength + in_direct->SenseInfoLength;
        if (!(input = malloc( async->size )))
        {
            free( fileio );
            return STATUS_NO_MEMORY;
        }
        async->buffer = input;

        /* The structures are bitwise identical except that the DataBuffer
         * member is a pointer instead of a ULONG_PTR. */
        memcpy( input, in_direct, sizeof(*input) );
        input->SenseInfoOffset = sizeof(*input);
        memcpy( input + 1, (char *)in_direct + in_direct->SenseInfoOffset, in_direct->SenseInfoLength );
        input->DataBufferOffset = sizeof(*input) + input->SenseInfoLength;
        memcpy( (char *)input + input->DataBufferOffset, in_direct->DataBuffer, in_direct->DataTransferLength );
    }

    SERVER_START_REQ( ioctl )
    {
        req->code        = IOCTL_SCSI_PASS_THROUGH;
        req->async       = server_async( handle, fileio, event, apc, apc_context, iosb_client_ptr(io) );
        wine_server_add_data( req, async->buffer, async->size );
        wine_server_set_reply( req, async->buffer, async->size );
        status = wine_server_call( req );
        wait_handle = wine_server_ptr_handle( reply->wait );
        options     = reply->options;
        if (wait_handle && status != STATUS_PENDING)
            set_sync_iosb( io, status, wine_server_reply_size( reply ), options );
    }
    SERVER_END_REQ;

    if (status != STATUS_PENDING) free( async );

    if (wait_handle) status = wait_async( wait_handle, (options & FILE_SYNCHRONOUS_IO_ALERT) );
    return status;
}

/* do an ioctl call through the server */
static NTSTATUS server_ioctl_file( HANDLE handle, HANDLE event,
                                   PIO_APC_ROUTINE apc, PVOID apc_context,
                                   IO_STATUS_BLOCK *io, UINT code,
                                   const void *in_buffer, UINT in_size,
                                   PVOID out_buffer, UINT out_size )
{
    struct async_irp *async;
    unsigned int status;
    HANDLE wait_handle;
    ULONG options;

    if (code == IOCTL_SCSI_PASS_THROUGH_DIRECT)
        return ioctl_scsi_pass_through_direct( handle, event, apc, apc_context, io, in_buffer, in_size, out_buffer, out_size );

    if (!(async = (struct async_irp *)alloc_fileio( sizeof(*async), irp_completion )))
        return STATUS_NO_MEMORY;
    async->buffer  = out_buffer;
    async->size    = out_size;

    SERVER_START_REQ( ioctl )
    {
        req->code        = code;
        req->async       = server_async( handle, &async->io, event, apc, apc_context, iosb_client_ptr(io) );
        wine_server_add_data( req, in_buffer, in_size );
        if ((code & 3) != METHOD_BUFFERED) wine_server_add_data( req, out_buffer, out_size );
        wine_server_set_reply( req, out_buffer, out_size );
        status = virtual_locked_server_call( req );
        wait_handle = wine_server_ptr_handle( reply->wait );
        options     = reply->options;
        if (wait_handle && status != STATUS_PENDING)
            set_sync_iosb( io, status, wine_server_reply_size( reply ), options );
    }
    SERVER_END_REQ;

    if (status == STATUS_NOT_SUPPORTED)
        WARN("Unsupported ioctl %x (device=%x access=%x func=%x method=%x)\n",
             code, code >> 16, (code >> 14) & 3, (code >> 2) & 0xfff, code & 3);

    if (status != STATUS_PENDING) free( async );

    if (wait_handle) status = wait_async( wait_handle, (options & FILE_SYNCHRONOUS_IO_ALERT) );
    return status;
}


struct io_timeouts
{
    int interval;   /* max interval between two bytes */
    int total;      /* total timeout for the whole operation */
    int end_time;   /* absolute time of end of operation */
};

/* retrieve the I/O timeouts to use for a given handle */
static unsigned int get_io_timeouts( HANDLE handle, enum server_fd_type type, ULONG count, BOOL is_read,
                                     struct io_timeouts *timeouts )
{
    timeouts->interval = timeouts->total = -1;

    switch(type)
    {
    case FD_TYPE_SERIAL:
    {
        /* GetCommTimeouts */
        SERIAL_TIMEOUTS st;

        if (sync_ioctl( handle, IOCTL_SERIAL_GET_TIMEOUTS, NULL, 0, &st, sizeof(st) ))
            break;

        if (is_read)
        {
            if (st.ReadIntervalTimeout)
                timeouts->interval = st.ReadIntervalTimeout;

            if (st.ReadTotalTimeoutMultiplier || st.ReadTotalTimeoutConstant)
            {
                timeouts->total = st.ReadTotalTimeoutConstant;
                if (st.ReadTotalTimeoutMultiplier != MAXDWORD)
                    timeouts->total += count * st.ReadTotalTimeoutMultiplier;
            }
            else if (st.ReadIntervalTimeout == MAXDWORD)
                timeouts->interval = timeouts->total = 0;
        }
        else  /* write */
        {
            if (st.WriteTotalTimeoutMultiplier || st.WriteTotalTimeoutConstant)
            {
                timeouts->total = st.WriteTotalTimeoutConstant;
                if (st.WriteTotalTimeoutMultiplier != MAXDWORD)
                    timeouts->total += count * st.WriteTotalTimeoutMultiplier;
            }
        }
        break;
    }
    case FD_TYPE_SOCKET:
    case FD_TYPE_CHAR:
        if (is_read) timeouts->interval = 0;  /* return as soon as we got something */
        break;
    default:
        break;
    }
    if (timeouts->total != -1) timeouts->end_time = NtGetTickCount() + timeouts->total;
    return STATUS_SUCCESS;
}


/* retrieve the timeout for the next wait, in milliseconds */
static inline int get_next_io_timeout( const struct io_timeouts *timeouts, ULONG already )
{
    int ret = -1;

    if (timeouts->total != -1)
    {
        ret = timeouts->end_time - NtGetTickCount();
        if (ret < 0) ret = 0;
    }
    if (already && timeouts->interval != -1)
    {
        if (ret == -1 || ret > timeouts->interval) ret = timeouts->interval;
    }
    return ret;
}


/* retrieve the avail_mode flag for async reads */
static NTSTATUS get_io_avail_mode( HANDLE handle, enum server_fd_type type, BOOL *avail_mode )
{
    NTSTATUS status = STATUS_SUCCESS;

    switch(type)
    {
    case FD_TYPE_SERIAL:
    {
        /* GetCommTimeouts */
        SERIAL_TIMEOUTS st;

        if (!(status = sync_ioctl( handle, IOCTL_SERIAL_GET_TIMEOUTS, NULL, 0, &st, sizeof(st) )))
        {
            *avail_mode = (!st.ReadTotalTimeoutMultiplier &&
                           !st.ReadTotalTimeoutConstant &&
                           st.ReadIntervalTimeout == MAXDWORD);
        }
        break;
    }
    case FD_TYPE_SOCKET:
    case FD_TYPE_CHAR:
        *avail_mode = TRUE;
        break;
    default:
        *avail_mode = FALSE;
        break;
    }
    return status;
}

/* register an async I/O for a file read; helper for NtReadFile */
static unsigned int register_async_file_read( HANDLE handle, HANDLE event,
                                              PIO_APC_ROUTINE apc, void *apc_user,
                                              client_ptr_t iosb, void *buffer,
                                              ULONG already, ULONG length, BOOL avail_mode )
{
    struct async_fileio_read *fileio;
    unsigned int status;

    if (!(fileio = (struct async_fileio_read *)alloc_fileio( sizeof(*fileio), async_read_proc )))
        return STATUS_NO_MEMORY;

    fileio->handle = handle;
    fileio->already = already;
    fileio->count = length;
    fileio->buffer = buffer;
    fileio->avail_mode = avail_mode;

    SERVER_START_REQ( register_async )
    {
        req->type   = ASYNC_TYPE_READ;
        req->count  = length;
        req->async  = server_async( handle, &fileio->io, event, apc, apc_user, iosb );
        status = wine_server_call( req );
    }
    SERVER_END_REQ;

    if (status != STATUS_PENDING) free( fileio );
    return status;
}

static void add_completion( HANDLE handle, ULONG_PTR value, NTSTATUS status, ULONG info, BOOL async )
{
    SERVER_START_REQ( add_fd_completion )
    {
        req->handle      = wine_server_obj_handle( handle );
        req->cvalue      = value;
        req->status      = status;
        req->information = info;
        req->async       = async;
        wine_server_call( req );
    }
    SERVER_END_REQ;
}

/* notify direct completion of async and close the wait handle if it is no longer needed */
void set_async_direct_result( HANDLE *async_handle, unsigned int options, IO_STATUS_BLOCK *io,
                              NTSTATUS status, ULONG_PTR information, BOOL mark_pending )
{
    unsigned int ret;

    /* if we got STATUS_ALERTED, we must have a valid async handle */
    assert( *async_handle );

    if (!NT_ERROR(status) && status != STATUS_PENDING)
        set_sync_iosb( io, status, information, options );

    SERVER_START_REQ( set_async_direct_result )
    {
        req->handle       = wine_server_obj_handle( *async_handle );
        req->status       = status;
        req->information  = information;
        req->mark_pending = mark_pending;
        ret = wine_server_call( req );
        if (ret == STATUS_SUCCESS)
            *async_handle = wine_server_ptr_handle( reply->handle );
    }
    SERVER_END_REQ;

    if (ret != STATUS_SUCCESS)
        ERR( "cannot report I/O result back to server: %#x\n", ret );
}

/* complete async file I/O, signaling completion in all ways necessary */
void file_complete_async( HANDLE handle, unsigned int options, HANDLE event, PIO_APC_ROUTINE apc, void *apc_user,
                          IO_STATUS_BLOCK *io, NTSTATUS status, ULONG_PTR information )
{
    ULONG_PTR iosb_ptr = iosb_client_ptr(io);

    set_sync_iosb( io, status, information, options );
    if (event) NtSetEvent( event, NULL );
    if (apc)
        NtQueueApcThread( GetCurrentThread(), (PNTAPCFUNC)apc, (ULONG_PTR)apc_user, iosb_ptr, 0 );
    else if (apc_user && !(options & (FILE_SYNCHRONOUS_IO_ALERT | FILE_SYNCHRONOUS_IO_NONALERT)))
        add_completion( handle, (ULONG_PTR)apc_user, status, information, FALSE );
}


static unsigned int set_pending_write( HANDLE device )
{
    unsigned int status;

    SERVER_START_REQ( set_serial_info )
    {
        req->handle = wine_server_obj_handle( device );
        req->flags  = SERIALINFO_PENDING_WRITE;
        status = wine_server_call( req );
    }
    SERVER_END_REQ;
    return status;
}


/******************************************************************************
 *              NtReadFile   (NTDLL.@)
 */
NTSTATUS WINAPI NtReadFile( HANDLE handle, HANDLE event, PIO_APC_ROUTINE apc, void *apc_user,
                            IO_STATUS_BLOCK *io, void *buffer, ULONG length,
                            LARGE_INTEGER *offset, ULONG *key )
{
    int result, unix_handle, needs_close;
    unsigned int options;
    struct io_timeouts timeouts;
    unsigned int status, ret_status;
    UINT total = 0;
    client_ptr_t iosb_ptr = iosb_client_ptr(io);
    enum server_fd_type type;
    ULONG_PTR cvalue = apc ? 0 : (ULONG_PTR)apc_user;
    BOOL send_completion = FALSE, async_read, timeout_init_done = FALSE;

    TRACE( "(%p,%p,%p,%p,%p,%p,0x%08x,%p,%p)\n",
           handle, event, apc, apc_user, io, buffer, length, offset, key );

    if (!io) return STATUS_ACCESS_VIOLATION;

    status = server_get_unix_fd( handle, FILE_READ_DATA, &unix_handle, &needs_close, &type, &options );
    if (status && status != STATUS_BAD_DEVICE_TYPE) return status;

    if (!virtual_check_buffer_for_write( buffer, length )) return STATUS_ACCESS_VIOLATION;

    if (status == STATUS_BAD_DEVICE_TYPE)
        return server_read_file( handle, event, apc, apc_user, io, buffer, length, offset, key );

    async_read = !(options & (FILE_SYNCHRONOUS_IO_ALERT | FILE_SYNCHRONOUS_IO_NONALERT));

    if (type == FD_TYPE_FILE)
    {
        if (async_read && (!offset || offset->QuadPart < 0))
        {
            status = STATUS_INVALID_PARAMETER;
            goto done;
        }

        if (offset && offset->QuadPart != FILE_USE_FILE_POINTER_POSITION)
        {
            /* async I/O doesn't make sense on regular files */
            while ((result = virtual_locked_pread( unix_handle, buffer, length, offset->QuadPart )) == -1)
            {
                if (errno != EINTR)
                {
                    status = errno_to_status( errno );
                    goto done;
                }
            }
            if (!async_read) /* update file pointer position */
                lseek( unix_handle, offset->QuadPart + result, SEEK_SET );

            total = result;
            status = (total || !length) ? STATUS_SUCCESS : STATUS_END_OF_FILE;
            goto done;
        }
    }
    else if (type == FD_TYPE_SERIAL || type == FD_TYPE_DEVICE)
    {
        if (async_read && (!offset || offset->QuadPart < 0))
        {
            status = STATUS_INVALID_PARAMETER;
            goto done;
        }
    }
    else if (type == FD_TYPE_SOCKET)
    {
        status = sock_read( handle, unix_handle, event, apc, apc_user, io, buffer, length );
        if (needs_close) close( unix_handle );
        return status;
    }

    if (type == FD_TYPE_SERIAL && async_read && length)
    {
        /* an asynchronous serial port read with a read interval timeout needs to
           skip the synchronous read to make sure that the server starts the read
           interval timer after the first read */
        if ((status = get_io_timeouts( handle, type, length, TRUE, &timeouts ))) goto err;
        if (timeouts.interval > 0)
        {
            status = register_async_file_read( handle, event, apc, apc_user, iosb_ptr,
                                               buffer, total, length, FALSE );
            goto err;
        }
    }

    for (;;)
    {
        if ((result = virtual_locked_read( unix_handle, (char *)buffer + total, length - total )) >= 0)
        {
            total += result;
            if (!result || total == length)
            {
                if (total)
                {
                    status = STATUS_SUCCESS;
                    goto done;
                }
                switch (type)
                {
                case FD_TYPE_FILE:
                case FD_TYPE_CHAR:
                case FD_TYPE_DEVICE:
                    status = length ? STATUS_END_OF_FILE : STATUS_SUCCESS;
                    goto done;
                case FD_TYPE_SERIAL:
                    if (!length)
                    {
                        status = STATUS_SUCCESS;
                        goto done;
                    }
                    break;
                default:
                    status = STATUS_PIPE_BROKEN;
                    goto err;
                }
            }
            else if (type == FD_TYPE_FILE) continue;  /* no async I/O on regular files */
        }
        else if (errno != EAGAIN)
        {
            if (errno == EINTR) continue;
            if (!total) status = errno_to_status( errno );
            goto err;
        }

        if (async_read)
        {
            BOOL avail_mode;

            if ((status = get_io_avail_mode( handle, type, &avail_mode ))) goto err;
            if (total && avail_mode)
            {
                status = STATUS_SUCCESS;
                goto done;
            }
            status = register_async_file_read( handle, event, apc, apc_user, iosb_ptr,
                                               buffer, total, length, avail_mode );
            goto err;
        }
        else  /* synchronous read, wait for the fd to become ready */
        {
            struct pollfd pfd;
            int ret, timeout;

            if (!timeout_init_done)
            {
                timeout_init_done = TRUE;
                if ((status = get_io_timeouts( handle, type, length, TRUE, &timeouts ))) goto err;
                if (event) NtResetEvent( event, NULL );
            }
            timeout = get_next_io_timeout( &timeouts, total );

            pfd.fd = unix_handle;
            pfd.events = POLLIN;

            if (!timeout || !(ret = poll( &pfd, 1, timeout )))
            {
                if (total)  /* return with what we got so far */
                    status = STATUS_SUCCESS;
                else
                    status = STATUS_TIMEOUT;
                goto done;
            }
            if (ret == -1 && errno != EINTR)
            {
                status = errno_to_status( errno );
                goto done;
            }
            /* will now restart the read */
        }
    }

done:
    send_completion = cvalue != 0;

err:
    if (needs_close) close( unix_handle );
    if (status == STATUS_SUCCESS || (status == STATUS_END_OF_FILE && (!async_read || type == FD_TYPE_FILE)))
    {
        set_sync_iosb( io, status, total, options );
        TRACE("= SUCCESS (%u)\n", total);
        if (event) NtSetEvent( event, NULL );
        if (apc && (!status || async_read)) NtQueueApcThread( GetCurrentThread(), (PNTAPCFUNC)apc,
                                                              (ULONG_PTR)apc_user, iosb_ptr, 0 );
    }
    else
    {
        TRACE("= 0x%08x\n", status);
        if (status != STATUS_PENDING && event) NtResetEvent( event, NULL );
    }

    ret_status = async_read && type == FD_TYPE_FILE && (status == STATUS_SUCCESS || status == STATUS_END_OF_FILE)
            ? STATUS_PENDING : status;

    if (send_completion && async_read)
        add_completion( handle, cvalue, status, total, ret_status == STATUS_PENDING );
    return ret_status;
}


/******************************************************************************
 *              NtReadFileScatter   (NTDLL.@)
 */
NTSTATUS WINAPI NtReadFileScatter( HANDLE file, HANDLE event, PIO_APC_ROUTINE apc, void *apc_user,
                                   IO_STATUS_BLOCK *io, FILE_SEGMENT_ELEMENT *segments,
                                   ULONG length, LARGE_INTEGER *offset, ULONG *key )
{
    int result, unix_handle, needs_close;
    unsigned int options, status;
    UINT pos = 0, total = 0;
    client_ptr_t iosb_ptr = iosb_client_ptr(io);
    enum server_fd_type type;
    ULONG_PTR cvalue = apc ? 0 : (ULONG_PTR)apc_user;
    BOOL send_completion = FALSE;

    TRACE( "(%p,%p,%p,%p,%p,%p,0x%08x,%p,%p),partial stub!\n",
           file, event, apc, apc_user, io, segments, length, offset, key );

    if (!io) return STATUS_ACCESS_VIOLATION;

    status = server_get_unix_fd( file, FILE_READ_DATA, &unix_handle, &needs_close, &type, &options );
    if (status) return status;

    if ((type != FD_TYPE_FILE) ||
        (options & (FILE_SYNCHRONOUS_IO_ALERT | FILE_SYNCHRONOUS_IO_NONALERT)) ||
        !(options & FILE_NO_INTERMEDIATE_BUFFERING))
    {
        status = STATUS_INVALID_PARAMETER;
        goto error;
    }

    while (length)
    {
        if (offset && offset->QuadPart != FILE_USE_FILE_POINTER_POSITION)
            result = pread( unix_handle, (char *)segments->Buffer + pos,
                            min( length - pos, page_size - pos ), offset->QuadPart + total );
        else
            result = read( unix_handle, (char *)segments->Buffer + pos, min( length - pos, page_size - pos ) );

        if (result == -1)
        {
            if (errno == EINTR) continue;
            status = errno_to_status( errno );
            break;
        }
        if (!result) break;
        total += result;
        length -= result;
        if ((pos += result) == page_size)
        {
            pos = 0;
            segments++;
        }
    }

    if (total == 0) status = STATUS_END_OF_FILE;

    send_completion = cvalue != 0;

    if (needs_close) close( unix_handle );
    set_sync_iosb( io, status, total, options );
    TRACE("= 0x%08x (%u)\n", status, total);
    if (event) NtSetEvent( event, NULL );
    if (apc) NtQueueApcThread( GetCurrentThread(), (PNTAPCFUNC)apc, (ULONG_PTR)apc_user, iosb_ptr, 0 );
    if (send_completion) add_completion( file, cvalue, status, total, TRUE );

    return STATUS_PENDING;

error:
    if (needs_close) close( unix_handle );
    if (event) NtResetEvent( event, NULL );
    TRACE("= 0x%08x\n", status);
    return status;
}


/******************************************************************************
 *              NtWriteFile   (NTDLL.@)
 */
NTSTATUS WINAPI NtWriteFile( HANDLE handle, HANDLE event, PIO_APC_ROUTINE apc, void *apc_user,
                             IO_STATUS_BLOCK *io, const void *buffer, ULONG length,
                             LARGE_INTEGER *offset, ULONG *key )
{
    int result, unix_handle, needs_close;
    unsigned int options;
    struct io_timeouts timeouts;
    unsigned int status, ret_status;
    UINT total = 0;
    client_ptr_t iosb_ptr = iosb_client_ptr(io);
    enum server_fd_type type;
    ULONG_PTR cvalue = apc ? 0 : (ULONG_PTR)apc_user;
    BOOL send_completion = FALSE, async_write, append_write = FALSE, timeout_init_done = FALSE;
    LARGE_INTEGER offset_eof;

    TRACE( "(%p,%p,%p,%p,%p,%p,0x%08x,%p,%p)\n",
           handle, event, apc, apc_user, io, buffer, length, offset, key );

    if (!io) return STATUS_ACCESS_VIOLATION;

    status = server_get_unix_fd( handle, FILE_WRITE_DATA, &unix_handle, &needs_close, &type, &options );
    if (status == STATUS_ACCESS_DENIED)
    {
        status = server_get_unix_fd( handle, FILE_APPEND_DATA, &unix_handle,
                                     &needs_close, &type, &options );
        append_write = TRUE;
    }
    if (status && status != STATUS_BAD_DEVICE_TYPE) return status;

    async_write = !(options & (FILE_SYNCHRONOUS_IO_ALERT | FILE_SYNCHRONOUS_IO_NONALERT));

    if (!virtual_check_buffer_for_read( buffer, length ))
    {
        status = STATUS_INVALID_USER_BUFFER;
        goto done;
    }

    if (status == STATUS_BAD_DEVICE_TYPE)
        return server_write_file( handle, event, apc, apc_user, io, buffer, length, offset, key );

    if (type == FD_TYPE_FILE)
    {
        if (async_write &&
            (!offset || (offset->QuadPart < 0 && offset->QuadPart != FILE_WRITE_TO_END_OF_FILE)))
        {
            status = STATUS_INVALID_PARAMETER;
            goto done;
        }

        if (append_write)
        {
            offset_eof.QuadPart = FILE_WRITE_TO_END_OF_FILE;
            offset = &offset_eof;
        }

        if (offset && offset->QuadPart != FILE_USE_FILE_POINTER_POSITION)
        {
            off_t off = offset->QuadPart;

            if (offset->QuadPart == FILE_WRITE_TO_END_OF_FILE)
            {
                struct stat st;

                if (fstat( unix_handle, &st ) == -1)
                {
                    status = errno_to_status( errno );
                    goto done;
                }
                off = st.st_size;
            }
            else if (offset->QuadPart < 0)
            {
                status = STATUS_INVALID_PARAMETER;
                goto done;
            }

            /* async I/O doesn't make sense on regular files */
            while ((result = pwrite( unix_handle, buffer, length, off )) == -1)
            {
                if (errno != EINTR)
                {
                    if (errno == EFAULT) status = STATUS_INVALID_USER_BUFFER;
                    else status = errno_to_status( errno );
                    goto done;
                }
            }

            if (!async_write) /* update file pointer position */
                lseek( unix_handle, off + result, SEEK_SET );

            total = result;
            status = STATUS_SUCCESS;
            goto done;
        }
    }
    else if (type == FD_TYPE_SERIAL || type == FD_TYPE_DEVICE)
    {
        if (async_write &&
            (!offset || (offset->QuadPart < 0 && offset->QuadPart != FILE_WRITE_TO_END_OF_FILE)))
        {
            status = STATUS_INVALID_PARAMETER;
            goto done;
        }
    }
    else if (type == FD_TYPE_SOCKET)
    {
        status = sock_write( handle, unix_handle, event, apc, apc_user, io, buffer, length );
        if (needs_close) close( unix_handle );
        return status;
    }

    for (;;)
    {
        result = write( unix_handle, (const char *)buffer + total, length - total );

        if (result >= 0)
        {
            total += result;
            if (total == length)
            {
                status = STATUS_SUCCESS;
                goto done;
            }
            if (type == FD_TYPE_FILE) continue;  /* no async I/O on regular files */
        }
        else if (errno != EAGAIN)
        {
            if (errno == EINTR) continue;
            if (!total)
            {
                if (errno == EFAULT) status = STATUS_INVALID_USER_BUFFER;
                else status = errno_to_status( errno );
            }
            goto err;
        }

        if (async_write)
        {
            struct async_fileio_write *fileio;

            fileio = (struct async_fileio_write *)alloc_fileio( sizeof(*fileio), async_write_proc );
            if (!fileio)
            {
                status = STATUS_NO_MEMORY;
                goto err;
            }
            fileio->handle = handle;
            fileio->already = total;
            fileio->count = length;
            fileio->buffer = buffer;

            SERVER_START_REQ( register_async )
            {
                req->type   = ASYNC_TYPE_WRITE;
                req->count  = length;
                req->async  = server_async( handle, &fileio->io, event, apc, apc_user, iosb_ptr );
                status = wine_server_call( req );
            }
            SERVER_END_REQ;

            if (status != STATUS_PENDING) free( fileio );
            goto err;
        }
        else  /* synchronous write, wait for the fd to become ready */
        {
            struct pollfd pfd;
            int ret, timeout;

            if (!timeout_init_done)
            {
                timeout_init_done = TRUE;
                if ((status = get_io_timeouts( handle, type, length, FALSE, &timeouts )))
                    goto err;
                if (event) NtResetEvent( event, NULL );
            }
            timeout = get_next_io_timeout( &timeouts, total );

            pfd.fd = unix_handle;
            pfd.events = POLLOUT;

            if (!timeout || !(ret = poll( &pfd, 1, timeout )))
            {
                /* return with what we got so far */
                status = total ? STATUS_SUCCESS : STATUS_TIMEOUT;
                goto done;
            }
            if (ret == -1 && errno != EINTR)
            {
                status = errno_to_status( errno );
                goto done;
            }
            /* will now restart the write */
        }
    }

done:
    send_completion = cvalue != 0;

err:
    if (needs_close) close( unix_handle );

    if (type == FD_TYPE_SERIAL && (status == STATUS_SUCCESS || status == STATUS_PENDING))
        set_pending_write( handle );

    if (status == STATUS_SUCCESS)
    {
        set_sync_iosb( io, status, total, options );
        TRACE("= SUCCESS (%u)\n", total);
        if (event) NtSetEvent( event, NULL );
        if (apc) NtQueueApcThread( GetCurrentThread(), (PNTAPCFUNC)apc, (ULONG_PTR)apc_user, iosb_ptr, 0 );
    }
    else
    {
        TRACE("= 0x%08x\n", status);
        if (status != STATUS_PENDING && event) NtResetEvent( event, NULL );
    }

    ret_status = async_write && type == FD_TYPE_FILE && status == STATUS_SUCCESS ? STATUS_PENDING : status;
    if (send_completion && async_write)
        add_completion( handle, cvalue, status, total, ret_status == STATUS_PENDING );
    return ret_status;
}


/******************************************************************************
 *              NtWriteFileGather   (NTDLL.@)
 */
NTSTATUS WINAPI NtWriteFileGather( HANDLE file, HANDLE event, PIO_APC_ROUTINE apc, void *apc_user,
                                   IO_STATUS_BLOCK *io, FILE_SEGMENT_ELEMENT *segments,
                                   ULONG length, LARGE_INTEGER *offset, ULONG *key )
{
    int result, unix_handle, needs_close;
    unsigned int options, status;
    UINT pos = 0, total = 0;
    enum server_fd_type type;

    TRACE( "(%p,%p,%p,%p,%p,%p,0x%08x,%p,%p),partial stub!\n",
           file, event, apc, apc_user, io, segments, length, offset, key );

    if (length % page_size) return STATUS_INVALID_PARAMETER;
    if (!io) return STATUS_ACCESS_VIOLATION;

    status = server_get_unix_fd( file, FILE_WRITE_DATA, &unix_handle, &needs_close, &type, &options );
    if (status) return status;

    if ((type != FD_TYPE_FILE) ||
        (options & (FILE_SYNCHRONOUS_IO_ALERT | FILE_SYNCHRONOUS_IO_NONALERT)) ||
        !(options & FILE_NO_INTERMEDIATE_BUFFERING))
    {
        status = STATUS_INVALID_PARAMETER;
        goto done;
    }

    while (length)
    {
        if (offset && offset->QuadPart != FILE_USE_FILE_POINTER_POSITION)
            result = pwrite( unix_handle, (char *)segments->Buffer + pos,
                             page_size - pos, offset->QuadPart + total );
        else
            result = write( unix_handle, (char *)segments->Buffer + pos, page_size - pos );

        if (result == -1)
        {
            if (errno == EINTR) continue;
            if (errno == EFAULT)
            {
                status = STATUS_INVALID_USER_BUFFER;
                goto done;
            }
            status = errno_to_status( errno );
            break;
        }
        if (!result)
        {
            status = STATUS_DISK_FULL;
            break;
        }
        total += result;
        length -= result;
        if ((pos += result) == page_size)
        {
            pos = 0;
            segments++;
        }
    }

 done:
    if (needs_close) close( unix_handle );
    if (status == STATUS_SUCCESS)
    {
        file_complete_async( file, options, event, apc, apc_user, io, status, total );
        TRACE("= SUCCESS (%u)\n", total);
    }
    else
    {
        TRACE("= 0x%08x\n", status);
        if (status != STATUS_PENDING && event) NtResetEvent( event, NULL );
    }
    return status;
}


static NTSTATUS server_set_file_info( HANDLE handle, IO_STATUS_BLOCK *io,
                                      void *ptr, ULONG len, FILE_INFORMATION_CLASS class )
{
    struct async_irp *async;
    HANDLE wait_handle;
    NTSTATUS ret;

    if (!(async = (struct async_irp *)alloc_fileio( sizeof(*async), irp_completion )))
        return STATUS_NO_MEMORY;
    async->buffer  = NULL;
    async->size    = 0;

    SERVER_START_REQ( set_file_info )
    {
        req->async = server_async( handle, &async->io, NULL, NULL, NULL, iosb_client_ptr(io) );
        req->handle = wine_server_obj_handle( handle );
        req->info_class = class;
        wine_server_add_data( req, ptr, len );
        ret = wine_server_call( req );
        wait_handle = wine_server_ptr_handle( reply->wait );
        if (wait_handle && ret != STATUS_PENDING)
        {
            io->Status      = ret;
            io->Information = 0;
        }
    }
    SERVER_END_REQ;

    if (ret != STATUS_PENDING) free( async );

    if (wait_handle) ret = wait_async( wait_handle, FALSE );

    if (ret == STATUS_NOT_IMPLEMENTED)
        FIXME( "unimplemented class %#x\n", class );
    return ret;
}


/******************************************************************************
 *              NtDeviceIoControlFile   (NTDLL.@)
 */
NTSTATUS WINAPI NtDeviceIoControlFile( HANDLE handle, HANDLE event, PIO_APC_ROUTINE apc, void *apc_context,
                                       IO_STATUS_BLOCK *io, ULONG code, void *in_buffer, ULONG in_size,
                                       void *out_buffer, ULONG out_size )
{
    ULONG device = (code >> 16);
    NTSTATUS status = STATUS_NOT_SUPPORTED;

    TRACE( "(%p,%p,%p,%p,%p,0x%08x,%p,0x%08x,%p,0x%08x)\n",
           handle, event, apc, apc_context, io, code,
           in_buffer, in_size, out_buffer, out_size );

    /* some broken applications call this frequently with INVALID_HANDLE_VALUE,
     * and run slowly if we make a server call every time */
    if (HandleToLong( handle ) == ~0)
        return STATUS_INVALID_HANDLE;

    switch (device)
    {
    case FILE_DEVICE_BEEP:
    case FILE_DEVICE_NETWORK:
        status = sock_ioctl( handle, event, apc, apc_context, io, code, in_buffer, in_size, out_buffer, out_size );
        break;
    case FILE_DEVICE_SERIAL_PORT:
        status = serial_DeviceIoControl( handle, event, apc, apc_context, io, code,
                                         in_buffer, in_size, out_buffer, out_size );
        break;
    case FILE_DEVICE_TAPE:
        status = tape_DeviceIoControl( handle, event, apc, apc_context, io, code,
                                       in_buffer, in_size, out_buffer, out_size );
        break;
    }

    if (status == STATUS_NOT_SUPPORTED || status == STATUS_BAD_DEVICE_TYPE)
        return server_ioctl_file( handle, event, apc, apc_context, io, code,
                                  in_buffer, in_size, out_buffer, out_size );
    return status;
}


/* helper for internal ioctl calls */
NTSTATUS sync_ioctl( HANDLE file, ULONG code, void *in_buffer, ULONG in_size, void *out_buffer, ULONG out_size )
{
    IO_STATUS_BLOCK32 io32;
    IO_STATUS_BLOCK io;

    /* the 32-bit iosb is filled for overlapped file handles */
    io.Pointer = &io32;
    return NtDeviceIoControlFile( file, NULL, NULL, NULL, &io, code, in_buffer, in_size, out_buffer, out_size );
}


/* Tell Valgrind to ignore any holes in structs we will be passing to the
 * server */
static void ignore_server_ioctl_struct_holes( ULONG code, const void *in_buffer, ULONG in_size )
{
#ifdef VALGRIND_MAKE_MEM_DEFINED
# define IGNORE_STRUCT_HOLE(buf, size, t, f1, f2) \
    do { \
        if (FIELD_OFFSET(t, f1) + sizeof(((t *)0)->f1) < FIELD_OFFSET(t, f2)) \
            if ((size) >= FIELD_OFFSET(t, f2)) \
                VALGRIND_MAKE_MEM_DEFINED( \
                    (const char *)(buf) + FIELD_OFFSET(t, f1) + sizeof(((t *)0)->f1), \
                    FIELD_OFFSET(t, f2) - FIELD_OFFSET(t, f1) + sizeof(((t *)0)->f1)); \
    } while (0)

    switch (code)
    {
    case FSCTL_PIPE_WAIT:
        IGNORE_STRUCT_HOLE(in_buffer, in_size, FILE_PIPE_WAIT_FOR_BUFFER, TimeoutSpecified, Name);
        break;
    }
#endif
}


/* FSCTL_SET_ZERO_DATA: deallocate the range where the file system can, else write zeros */
static NTSTATUS zero_file_range( int fd, LONGLONG start, LONGLONG end )
{
    static const char zeros[65536];
    ssize_t ret;

    if (start >= end) return STATUS_SUCCESS;
#ifdef FALLOC_FL_PUNCH_HOLE
    if (!fallocate( fd, FALLOC_FL_PUNCH_HOLE | FALLOC_FL_KEEP_SIZE, start, end - start )) return STATUS_SUCCESS;
    if (errno != EOPNOTSUPP && errno != ENOSYS) return errno_to_status( errno );
#endif
    while (start < end)
    {
        if ((ret = pwrite( fd, zeros, min( end - start, (LONGLONG)sizeof(zeros) ), start )) == -1)
        {
            if (errno == EINTR) continue;
            return errno_to_status( errno );
        }
        start += ret;
    }
    return STATUS_SUCCESS;
}


/******************************************************************************
 *              NtFsControlFile   (NTDLL.@)
 */
NTSTATUS WINAPI NtFsControlFile( HANDLE handle, HANDLE event, PIO_APC_ROUTINE apc, void *apc_context,
                                 IO_STATUS_BLOCK *io, ULONG code, void *in_buffer, ULONG in_size,
                                 void *out_buffer, ULONG out_size )
{
    unsigned int options;
    int fd, needs_close;
    ULONG_PTR size = 0;
    NTSTATUS status;

    TRACE( "(%p,%p,%p,%p,%p,0x%08x,%p,0x%08x,%p,0x%08x)\n",
           handle, event, apc, apc_context, io, code,
           in_buffer, in_size, out_buffer, out_size );

    if (!io) return STATUS_INVALID_PARAMETER;

    status = server_get_unix_fd( handle, 0, &fd, &needs_close, NULL, &options );
    if (status && status != STATUS_BAD_DEVICE_TYPE)
        return status;
    if (needs_close) close( fd );

    ignore_server_ioctl_struct_holes( code, in_buffer, in_size );

    switch (code)
    {
    case FSCTL_PIPE_IMPERSONATE:
        /* WineExplorer: the server impersonates the pipe's client (its recorded token, also for a client
         * bridged from a session), so this is no stub any more; stock Wine prints a FIXME here */
        TRACE("FSCTL_PIPE_IMPERSONATE\n");
        return server_ioctl_file( handle, event, apc, apc_context, io, code,
                                  in_buffer, in_size, out_buffer, out_size );

    case FSCTL_IS_VOLUME_MOUNTED:
        FIXME("stub! return success - Unsupported fsctl %x (device=%x access=%x func=%x method=%x)\n",
              code, code >> 16, (code >> 14) & 3, (code >> 2) & 0xfff, code & 3);
        status = STATUS_SUCCESS;
        break;

    case FSCTL_GET_RETRIEVAL_POINTERS:
    {
        RETRIEVAL_POINTERS_BUFFER *buffer = (RETRIEVAL_POINTERS_BUFFER *)out_buffer;

        FIXME("stub: FSCTL_GET_RETRIEVAL_POINTERS\n");

        if (out_size >= sizeof(RETRIEVAL_POINTERS_BUFFER))
        {
            buffer->ExtentCount                 = 1;
            buffer->StartingVcn.QuadPart        = 1;
            buffer->Extents[0].NextVcn.QuadPart = 0;
            buffer->Extents[0].Lcn.QuadPart     = 0;
            size = sizeof(RETRIEVAL_POINTERS_BUFFER);
            status = STATUS_SUCCESS;
        }
        else
        {
            status = STATUS_BUFFER_TOO_SMALL;
        }
        break;
    }

    case FSCTL_GET_OBJECT_ID:
    {
        FILE_OBJECTID_BUFFER *info = out_buffer;
        int fd, needs_close;
        struct stat st;

        if (out_size >= sizeof(*info))
        {
            status = server_get_unix_fd( handle, 0, &fd, &needs_close, NULL, NULL );
            if (status) break;
            fstat( fd, &st );
            if (needs_close) close( fd );
            memset( info, 0, sizeof(*info) );
            memcpy( info->ObjectId, &st.st_dev, sizeof(st.st_dev) );
            memcpy( info->ObjectId + 8, &st.st_ino, sizeof(st.st_ino) );
            size = sizeof(*info);
        }
        else status = STATUS_BUFFER_TOO_SMALL;
        break;
    }

    case FSCTL_SET_SPARSE:
        TRACE("FSCTL_SET_SPARSE: Ignoring request\n");
        status = STATUS_SUCCESS;
        break;

    case FSCTL_SET_ZERO_DATA:
    {
        const FILE_ZERO_DATA_INFORMATION *info = in_buffer;
        struct stat st;

        if (!info || in_size < sizeof(*info) || info->FileOffset.QuadPart < 0 ||
            info->BeyondFinalZero.QuadPart < info->FileOffset.QuadPart)
        {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        if ((status = server_get_unix_fd( handle, FILE_WRITE_DATA, &fd, &needs_close, NULL, NULL ))) break;
        if (fstat( fd, &st ) == -1) status = errno_to_status( errno );
        /* zeroing past the end does not extend the file */
        else status = zero_file_range( fd, info->FileOffset.QuadPart,
                                       min( info->BeyondFinalZero.QuadPart, (LONGLONG)st.st_size ) );
        if (needs_close) close( fd );
        break;
    }

    default:
        return server_ioctl_file( handle, event, apc, apc_context, io, code,
                                  in_buffer, in_size, out_buffer, out_size );
    }

    if (!NT_ERROR(status) && status != STATUS_PENDING)
        file_complete_async( handle, options, event, apc, apc_context, io, status, size );
    return status;
}


/******************************************************************************
 *              NtFlushBuffersFile   (NTDLL.@)
 */
NTSTATUS WINAPI NtFlushBuffersFile( HANDLE handle, IO_STATUS_BLOCK *io )
{
    return NtFlushBuffersFileEx( handle, 0, NULL, 0, io );
}


/* copies at most length bytes; the kernel does it where it can, without the data coming here, and a file system that shares
 * the blocks of a copy (btrfs, XFS) or a file server need not even do that */
static ssize_t copy_file_chunk( int source, int dest, size_t length, off_t source_offset, off_t dest_offset )
{
    size_t done = 0;
    char *buffer;
    ssize_t ret = 0;
    struct stat st1, st2;

    /* parts of one file that overlap: Linux does not copy those, and the loop below would copy what it has written */
    if (!fstat( source, &st1 ) && !fstat( dest, &st2 ) && st1.st_dev == st2.st_dev && st1.st_ino == st2.st_ino &&
        source_offset < dest_offset + (off_t)length && dest_offset < source_offset + (off_t)length)
    {
        errno = EINVAL;
        return -1;
    }

#ifdef __linux__
    while (done < length)
    {
        loff_t from = source_offset + done, to = dest_offset + done;

        ret = syscall( __NR_copy_file_range, source, &from, dest, &to, length - done, 0 );
        if (ret > 0) done += ret;
        else if (ret == -1 && errno == EINTR) continue;
        /* the end, two file systems, or none that can: the ordinary way finds out, and has the error */
        else break;
    }
    if (done == length) return done;
#endif

    if (!(buffer = malloc( 65536 )))
    {
        errno = ENOMEM;
        return -1;
    }
    while (done < length)
    {
        size_t part = min( length - done, 65536 ), written;

        while ((ret = pread( source, buffer, part, source_offset + done )) == -1 && errno == EINTR) ;
        if (ret <= 0) break;
        part = ret;
        for (written = 0; written < part; written += ret)
        {
            while ((ret = pwrite( dest, buffer + written, part - written, dest_offset + done + written )) == -1 && errno == EINTR) ;
            if (ret == 0) errno = ENOSPC;
            if (ret <= 0)
            {
                free( buffer );
                return -1;
            }
        }
        done += part;
        ret = part;
    }
    free( buffer );
    return ret == -1 ? -1 : done;
}


/******************************************************************************
 *              NtCopyFileChunk   (NTDLL.@)
 *
 * What CopyFile uses on Windows 11. The keys of locked parts are not looked at, nor are locks by NtReadFile.
 */
NTSTATUS WINAPI NtCopyFileChunk( HANDLE source, HANDLE dest, HANDLE event, IO_STATUS_BLOCK *io, ULONG length,
                                 LARGE_INTEGER *source_offset, LARGE_INTEGER *dest_offset,
                                 ULONG *source_key, ULONG *dest_key, ULONG flags )
{
    enum server_fd_type source_type, dest_type;
    int source_fd, dest_fd, source_close, dest_close;
    unsigned int status;
    ssize_t ret;

    TRACE( "(%p,%p,%p,%p,0x%08x,%p,%p,%p,%p,0x%08x)\n", source, dest, event, io, length, source_offset, dest_offset,
           source_key, dest_key, flags );

    if (!io || !source_offset || !dest_offset || !virtual_check_buffer_for_write( io, sizeof(*io) )) return STATUS_ACCESS_VIOLATION;
    if (source_offset->QuadPart < 0 || source_offset->QuadPart > (~(ULONGLONG)0 >> 1) - length ||
        dest_offset->QuadPart < 0 || dest_offset->QuadPart > (~(ULONGLONG)0 >> 1) - length) return STATUS_INVALID_PARAMETER;
    if (flags) FIXME( "flags 0x%08x ignored\n", flags );

    if ((status = server_get_unix_fd( source, FILE_READ_DATA, &source_fd, &source_close, &source_type, NULL ))) return status;
    if (!(status = server_get_unix_fd( dest, FILE_WRITE_DATA, &dest_fd, &dest_close, &dest_type, NULL )))
    {
        if (source_type != FD_TYPE_FILE || dest_type != FD_TYPE_FILE) status = STATUS_NOT_SUPPORTED;
        else
        {
            ret = copy_file_chunk( source_fd, dest_fd, length, source_offset->QuadPart, dest_offset->QuadPart );
            if (ret == -1) status = errno_to_status( errno );
            else if (!ret && length) status = STATUS_END_OF_FILE;
            io->Status = status;
            io->Information = ret == -1 ? 0 : ret;
            if (event && ret != -1) NtSetEvent( event, NULL );
        }
        if (dest_close) close( dest_fd );
    }
    if (source_close) close( source_fd );
    return status;
}


/******************************************************************************
 *              NtFlushBuffersFileEx   (NTDLL.@)
 */
NTSTATUS WINAPI NtFlushBuffersFileEx( HANDLE handle, ULONG flags, void *params, ULONG size, IO_STATUS_BLOCK *io )
{
    NTSTATUS ret;
    HANDLE wait_handle;
    enum server_fd_type type;
    int fd, needs_close;

    TRACE( "(%p,0x%08x,%p,0x%08x,%p)\n", handle, flags, params, size, io );

    if (flags) FIXME( "flags 0x%08x ignored\n", flags );
    if (params || size) FIXME( "params %p/0x%08x ignored\n", params, size );

    if (!io || !virtual_check_buffer_for_write( io, sizeof(*io) )) return STATUS_ACCESS_VIOLATION;

    ret = server_get_unix_fd( handle, FILE_WRITE_DATA, &fd, &needs_close, &type, NULL );
    if (ret == STATUS_ACCESS_DENIED)
        ret = server_get_unix_fd( handle, FILE_APPEND_DATA, &fd, &needs_close, &type, NULL );

    if (!ret && (type == FD_TYPE_FILE || type == FD_TYPE_DIR || type == FD_TYPE_CHAR))
    {
        if (fsync(fd)) ret = errno_to_status( errno );
        io->Status      = ret;
        io->Information = 0;
    }
    else if (!ret && type == FD_TYPE_SERIAL)
    {
        ret = serial_FlushBuffersFile( fd );
    }
    else if (ret != STATUS_ACCESS_DENIED)
    {
        struct async_irp *async;

        if (!(async = (struct async_irp *)alloc_fileio( sizeof(*async), irp_completion )))
            return STATUS_NO_MEMORY;
        async->buffer  = NULL;
        async->size    = 0;

        SERVER_START_REQ( flush )
        {
            req->async = server_async( handle, &async->io, NULL, NULL, NULL, iosb_client_ptr(io) );
            ret = wine_server_call( req );
            wait_handle = wine_server_ptr_handle( reply->event );
            if (wait_handle && ret != STATUS_PENDING)
            {
                io->Status      = ret;
                io->Information = 0;
            }
        }
        SERVER_END_REQ;

        if (ret != STATUS_PENDING) free( async );

        if (wait_handle) ret = wait_async( wait_handle, FALSE );
    }

    if (needs_close) close( fd );
    return ret;
}


static NTSTATUS cancel_io( HANDLE handle, IO_STATUS_BLOCK *io, IO_STATUS_BLOCK *io_status,
                           BOOL only_thread )
{
    HANDLE cancel_handle;
    unsigned int status;

    SERVER_START_REQ( cancel_async )
    {
        req->handle      = wine_server_obj_handle( handle );
        req->iosb        = wine_server_client_ptr( io );
        req->only_thread = only_thread;
        if (!(status = wine_server_call( req )))
            cancel_handle = wine_server_ptr_handle( reply->cancel_handle );
    }
    SERVER_END_REQ;

    if (!status && cancel_handle)
    {
        NtWaitForSingleObject( cancel_handle, TRUE, NULL );
        NtClose( cancel_handle );
    }
    else if (status == STATUS_INVALID_HANDLE)
    {
        return status;
    }

    io_status->Status = status;
    io_status->Information = 0;

    return status;
}


/**************************************************************************
 *           NtCancelIoFile   (NTDLL.@)
 */
NTSTATUS WINAPI NtCancelIoFile( HANDLE handle, IO_STATUS_BLOCK *io_status )
{
    TRACE( "%p %p\n", handle, io_status );

    return cancel_io( handle, NULL, io_status, TRUE );
}


/**************************************************************************
 *           NtCancelIoFileEx   (NTDLL.@)
 */
NTSTATUS WINAPI NtCancelIoFileEx( HANDLE handle, IO_STATUS_BLOCK *io, IO_STATUS_BLOCK *io_status )
{
    TRACE( "%p %p %p\n", handle, io, io_status );

    return cancel_io( handle, io, io_status, FALSE );
}


/**************************************************************************
 *           NtCancelSynchronousIoFile (NTDLL.@)
 */
NTSTATUS WINAPI NtCancelSynchronousIoFile( HANDLE handle, IO_STATUS_BLOCK *io, IO_STATUS_BLOCK *io_status )
{
    unsigned int status;

    TRACE( "(%p %p %p)\n", handle, io, io_status );

    SERVER_START_REQ( cancel_sync )
    {
        req->handle = wine_server_obj_handle( handle );
        req->iosb   = wine_server_client_ptr( io );
        status = wine_server_call( req );
    }
    SERVER_END_REQ;

    io_status->Status = status;
    io_status->Information = 0;
    return status;
}

/******************************************************************
 *           NtLockFile   (NTDLL.@)
 */
NTSTATUS WINAPI NtLockFile( HANDLE file, HANDLE event, PIO_APC_ROUTINE apc, void* apc_user,
                            IO_STATUS_BLOCK *io_status, LARGE_INTEGER *offset,
                            LARGE_INTEGER *count, ULONG *key, BOOLEAN dont_wait, BOOLEAN exclusive )
{
    static int warn;
    unsigned int ret;
    HANDLE handle;
    BOOLEAN async;

    if (apc || io_status || key)
    {
        FIXME("Unimplemented yet parameter\n");
        return STATUS_NOT_IMPLEMENTED;
    }
    if (apc_user && !warn++) FIXME("I/O completion on lock not implemented yet\n");

    for (;;)
    {
        SERVER_START_REQ( lock_file )
        {
            req->handle      = wine_server_obj_handle( file );
            req->offset      = offset->QuadPart;
            req->count       = count->QuadPart;
            req->shared      = !exclusive;
            req->wait        = !dont_wait;
            ret = wine_server_call( req );
            handle = wine_server_ptr_handle( reply->handle );
            async  = reply->overlapped;
        }
        SERVER_END_REQ;
        if (ret != STATUS_PENDING)
        {
            if (!ret && event) NtSetEvent( event, NULL );
            return ret;
        }
        if (async)
        {
            FIXME( "Async I/O lock wait not implemented, might deadlock\n" );
            if (handle) NtClose( handle );
            return STATUS_PENDING;
        }
        if (handle)
        {
            NtWaitForSingleObject( handle, FALSE, NULL );
            NtClose( handle );
        }
        else  /* Unix lock conflict, sleep a bit and retry */
        {
            LARGE_INTEGER time;
            time.QuadPart = -100 * (ULONGLONG)10000;
            NtDelayExecution( FALSE, &time );
        }
    }
}


/******************************************************************
 *           NtUnlockFile   (NTDLL.@)
 */
NTSTATUS WINAPI NtUnlockFile( HANDLE handle, IO_STATUS_BLOCK *io_status, LARGE_INTEGER *offset,
                              LARGE_INTEGER *count, ULONG *key )
{
    unsigned int status;

    TRACE( "%p %p %s %s\n",
           handle, io_status, wine_dbgstr_longlong(offset->QuadPart), wine_dbgstr_longlong(count->QuadPart) );

    io_status->Information = 0;
    if (key)
    {
        FIXME("Unimplemented yet parameter\n");
        return (io_status->Status = STATUS_NOT_IMPLEMENTED);
    }

    SERVER_START_REQ( unlock_file )
    {
        req->handle = wine_server_obj_handle( handle );
        req->offset = offset->QuadPart;
        req->count  = count->QuadPart;
        status = wine_server_call( req );
    }
    SERVER_END_REQ;

    return (io_status->Status = status);
}


static BOOL read_changes_apc( void *user, ULONG_PTR *info, unsigned int *status )
{
    struct async_fileio_read_changes *fileio = user;
    int size = 0;

    if (*status == STATUS_ALERTED)
    {
        SERVER_START_REQ( read_change )
        {
            req->handle = wine_server_obj_handle( fileio->handle );
            wine_server_set_reply( req, fileio->data, fileio->data_size );
            *status = wine_server_call( req );
            size = wine_server_reply_size( reply );
        }
        SERVER_END_REQ;

        if (*status == STATUS_SUCCESS && fileio->buffer)
        {
            FILE_NOTIFY_INFORMATION *pfni = fileio->buffer;
            int i, left = fileio->buffer_size;
            DWORD *last_entry_offset = NULL;
            struct filesystem_event *event = (struct filesystem_event*)fileio->data;

            while (size && left >= sizeof(*pfni))
            {
                DWORD len = (left - offsetof(FILE_NOTIFY_INFORMATION, FileName)) / sizeof(WCHAR);

                /* convert to an NT style path */
                for (i = 0; i < event->len; i++)
                    if (event->name[i] == '/') event->name[i] = '\\';

                pfni->Action = event->action;
                pfni->FileNameLength = ntdll_umbstowcs( event->name, event->len, pfni->FileName, len );
                last_entry_offset = &pfni->NextEntryOffset;

                if (pfni->FileNameLength == len) break;

                i = offsetof(FILE_NOTIFY_INFORMATION, FileName[pfni->FileNameLength]);
                pfni->FileNameLength *= sizeof(WCHAR);
                pfni->NextEntryOffset = i;
                pfni = (FILE_NOTIFY_INFORMATION*)((char*)pfni + i);
                left -= i;

                i = (offsetof(struct filesystem_event, name[event->len])
                     + sizeof(int)-1) / sizeof(int) * sizeof(int);
                event = (struct filesystem_event*)((char*)event + i);
                size -= i;
            }

            if (size)
            {
                *status = STATUS_NOTIFY_ENUM_DIR;
                size = 0;
            }
            else
            {
                if (last_entry_offset) *last_entry_offset = 0;
                size = fileio->buffer_size - left;
            }
        }
        else
        {
            *status = STATUS_NOTIFY_ENUM_DIR;
            size = 0;
        }
    }

    *info = size;
    release_fileio( &fileio->io );
    return TRUE;
}

#define FILE_NOTIFY_ALL        (  \
 FILE_NOTIFY_CHANGE_FILE_NAME   | \
 FILE_NOTIFY_CHANGE_DIR_NAME    | \
 FILE_NOTIFY_CHANGE_ATTRIBUTES  | \
 FILE_NOTIFY_CHANGE_SIZE        | \
 FILE_NOTIFY_CHANGE_LAST_WRITE  | \
 FILE_NOTIFY_CHANGE_LAST_ACCESS | \
 FILE_NOTIFY_CHANGE_CREATION    | \
 FILE_NOTIFY_CHANGE_SECURITY   )

/******************************************************************************
 *              NtNotifyChangeDirectoryFile   (NTDLL.@)
 */
NTSTATUS WINAPI NtNotifyChangeDirectoryFile( HANDLE handle, HANDLE event, PIO_APC_ROUTINE apc,
                                             void *apc_context, IO_STATUS_BLOCK *iosb, void *buffer,
                                             ULONG buffer_size, ULONG filter, BOOLEAN subtree )
{
    struct async_fileio_read_changes *fileio;
    unsigned int status;
    ULONG size = max( 4096, buffer_size );

    TRACE( "%p %p %p %p %p %p %u %u %d\n",
           handle, event, apc, apc_context, iosb, buffer, buffer_size, filter, subtree );

    if (!iosb) return STATUS_ACCESS_VIOLATION;
    if (filter == 0 || (filter & ~FILE_NOTIFY_ALL)) return STATUS_INVALID_PARAMETER;

    fileio = (struct async_fileio_read_changes *)alloc_fileio(
        offsetof(struct async_fileio_read_changes, data[size]), read_changes_apc );
    if (!fileio) return STATUS_NO_MEMORY;

    fileio->handle      = handle;
    fileio->buffer      = buffer;
    fileio->buffer_size = buffer_size;
    fileio->data_size   = size;

    SERVER_START_REQ( read_directory_changes )
    {
        req->filter    = filter;
        req->want_data = (buffer != NULL);
        req->subtree   = subtree;
        req->async     = server_async( handle, &fileio->io, event, apc, apc_context, iosb_client_ptr(iosb) );
        status = wine_server_call( req );
    }
    SERVER_END_REQ;

    if (status != STATUS_PENDING) free( fileio );
    return status;
}


#if defined(__FreeBSD__) || defined(__FreeBSD_kernel__) || defined(__NetBSD__) || defined(__OpenBSD__) || defined(__DragonFly__) || defined(__APPLE__)
/* helper for FILE_GetDeviceInfo to hide some platform differences in fstatfs */
static inline void get_device_info_fstatfs( FILE_FS_DEVICE_INFORMATION *info, const char *fstypename,
                                            unsigned int flags )
{
    if (!strcmp("cd9660", fstypename) || !strcmp("udf", fstypename))
    {
        info->DeviceType = FILE_DEVICE_CD_ROM_FILE_SYSTEM;
        /* Don't assume read-only, let the mount options set it below */
        info->Characteristics |= FILE_REMOVABLE_MEDIA;
    }
    else if (!strcmp("nfs", fstypename) || !strcmp("nwfs", fstypename) ||
             !strcmp("smbfs", fstypename) || !strcmp("afpfs", fstypename))
    {
        info->DeviceType = FILE_DEVICE_NETWORK_FILE_SYSTEM;
        info->Characteristics |= FILE_REMOTE_DEVICE;
    }
    else if (!strcmp("procfs", fstypename))
        info->DeviceType = FILE_DEVICE_VIRTUAL_DISK;
    else
        info->DeviceType = FILE_DEVICE_DISK_FILE_SYSTEM;

    if (flags & MNT_RDONLY)
        info->Characteristics |= FILE_READ_ONLY_DEVICE;

    if (!(flags & MNT_LOCAL))
    {
        info->DeviceType = FILE_DEVICE_NETWORK_FILE_SYSTEM;
        info->Characteristics |= FILE_REMOTE_DEVICE;
    }
}
#endif

static inline BOOL is_device_placeholder( int fd )
{
    static const char wine_placeholder[] = "Wine device placeholder";
    char buffer[sizeof(wine_placeholder)-1];

    if (pread( fd, buffer, sizeof(wine_placeholder) - 1, 0 ) != sizeof(wine_placeholder) - 1)
        return FALSE;
    return !memcmp( buffer, wine_placeholder, sizeof(wine_placeholder) - 1 );
}

NTSTATUS get_device_info( int fd, FILE_FS_DEVICE_INFORMATION *info )
{
    struct stat st;

    info->Characteristics = 0;
    if (fstat( fd, &st ) < 0) return errno_to_status( errno );
    if (S_ISCHR( st.st_mode ))
    {
        info->DeviceType = FILE_DEVICE_UNKNOWN;
#ifdef linux
        switch(major(st.st_rdev))
        {
        case MEM_MAJOR:
            info->DeviceType = FILE_DEVICE_NULL;
            break;
        case TTY_MAJOR:
            info->DeviceType = FILE_DEVICE_SERIAL_PORT;
            break;
        case LP_MAJOR:
            info->DeviceType = FILE_DEVICE_PARALLEL_PORT;
            break;
        case SCSI_TAPE_MAJOR:
            info->DeviceType = FILE_DEVICE_TAPE;
            break;
        }
#elif defined(__FreeBSD__) || defined(__FreeBSD_kernel__) || defined(__APPLE__)
        {
            int d_type;
            if (ioctl(fd, FIODTYPE, &d_type) == 0)
            {
                switch(d_type)
                {
                case D_TAPE:
                    info->DeviceType = FILE_DEVICE_TAPE;
                    break;
                case D_DISK:
                    info->DeviceType = FILE_DEVICE_DISK;
#if defined(__APPLE__)
                    if (major(st.st_rdev) == 3 && minor(st.st_rdev) == 2) info->DeviceType = FILE_DEVICE_NULL;
#endif
                    break;
                case D_TTY:
                    info->DeviceType = FILE_DEVICE_SERIAL_PORT;
                    break;
#if defined(__FreeBSD__) || defined(__FreeBSD_kernel__)
                case D_MEM:
                    info->DeviceType = FILE_DEVICE_NULL;
                    break;
#endif
                }
                /* no special d_type for parallel ports */
            }
        }
#endif
    }
    else if (S_ISBLK( st.st_mode ))
    {
        info->DeviceType = FILE_DEVICE_DISK;
    }
    else if (S_ISFIFO( st.st_mode ) || S_ISSOCK( st.st_mode ))
    {
        info->DeviceType = FILE_DEVICE_NAMED_PIPE;
    }
    else if (is_device_placeholder( fd ))
    {
        info->DeviceType = FILE_DEVICE_DISK;
    }
    else  /* regular file or directory */
    {
#if defined(linux) && defined(HAVE_FSTATFS)
        struct statfs stfs;

        /* check for floppy disk */
        if (major(st.st_dev) == FLOPPY_MAJOR)
            info->Characteristics |= FILE_REMOVABLE_MEDIA;

        if (fstatfs( fd, &stfs ) < 0) stfs.f_type = 0;
        switch (stfs.f_type)
        {
        case 0x9660:      /* iso9660 */
        case 0x9fa1:      /* supermount */
        case 0x15013346:  /* udf */
            info->DeviceType = FILE_DEVICE_CD_ROM_FILE_SYSTEM;
            info->Characteristics |= FILE_REMOVABLE_MEDIA|FILE_READ_ONLY_DEVICE;
            break;
        case 0x6969:  /* nfs */
        case 0xff534d42: /* cifs */
        case 0xfe534d42: /* smb2 */
        case 0x517b:  /* smbfs */
        case 0x564c:  /* ncpfs */
            info->DeviceType = FILE_DEVICE_NETWORK_FILE_SYSTEM;
            info->Characteristics |= FILE_REMOTE_DEVICE;
            break;
        case 0x1373:      /* devfs */
        case 0x9fa0:      /* procfs */
            info->DeviceType = FILE_DEVICE_VIRTUAL_DISK;
            break;
        case 0x01021994:  /* tmpfs */
        case 0x28cd3d45:  /* cramfs */
            /* Don't map these to FILE_DEVICE_VIRTUAL_DISK by default. Virtual
             * filesystems are rare on Windows, and some programs refuse to
             * recognize them as valid. */
        default:
            info->DeviceType = FILE_DEVICE_DISK_FILE_SYSTEM;
            break;
        }
#elif defined(__FreeBSD__) || defined(__FreeBSD_kernel__) || defined(__OpenBSD__) || defined(__DragonFly__) || defined(__APPLE__)
        struct statfs stfs;

        if (fstatfs( fd, &stfs ) < 0)
            info->DeviceType = FILE_DEVICE_DISK_FILE_SYSTEM;
        else
            get_device_info_fstatfs( info, stfs.f_fstypename, stfs.f_flags );
#elif defined(__NetBSD__)
        struct statvfs stfs;

        if (fstatvfs( fd, &stfs) < 0)
            info->DeviceType = FILE_DEVICE_DISK_FILE_SYSTEM;
        else
            get_device_info_fstatfs( info, stfs.f_fstypename, stfs.f_flag );
#elif defined(sun)
        /* Use dkio to work out device types */
        {
# include <sys/dkio.h>
# include <sys/vtoc.h>
            struct dk_cinfo dkinf;
            int retval = ioctl(fd, DKIOCINFO, &dkinf);
            if(retval==-1){
                WARN("Unable to get disk device type information - assuming a disk like device\n");
                info->DeviceType = FILE_DEVICE_DISK_FILE_SYSTEM;
            }
            switch (dkinf.dki_ctype)
            {
            case DKC_CDROM:
                info->DeviceType = FILE_DEVICE_CD_ROM_FILE_SYSTEM;
                info->Characteristics |= FILE_REMOVABLE_MEDIA|FILE_READ_ONLY_DEVICE;
                break;
            case DKC_NCRFLOPPY:
            case DKC_SMSFLOPPY:
            case DKC_INTEL82072:
            case DKC_INTEL82077:
                info->DeviceType = FILE_DEVICE_DISK_FILE_SYSTEM;
                info->Characteristics |= FILE_REMOVABLE_MEDIA;
                break;
            case DKC_MD:
            /* Don't map these to FILE_DEVICE_VIRTUAL_DISK by default. Virtual
             * filesystems are rare on Windows, and some programs refuse to
             * recognize them as valid. */
            default:
                info->DeviceType = FILE_DEVICE_DISK_FILE_SYSTEM;
            }
        }
#else
        static int warned;
        if (!warned++) FIXME( "device info not properly supported on this platform\n" );
        info->DeviceType = FILE_DEVICE_DISK_FILE_SYSTEM;
#endif
        info->Characteristics |= FILE_DEVICE_IS_MOUNTED;
    }
    return STATUS_SUCCESS;
}


/******************************************************************************
 *              NtQueryVolumeInformationFile   (NTDLL.@)
 */
NTSTATUS WINAPI NtQueryVolumeInformationFile( HANDLE handle, IO_STATUS_BLOCK *io,
                                              void *buffer, ULONG length,
                                              FS_INFORMATION_CLASS info_class )
{
    int fd, needs_close;
    unsigned int status;

    status = server_get_unix_fd( handle, 0, &fd, &needs_close, NULL, NULL );
    if (status == STATUS_BAD_DEVICE_TYPE)
    {
        struct async_irp *async;
        HANDLE wait_handle;

        if (!(async = (struct async_irp *)alloc_fileio( sizeof(*async), irp_completion )))
            return STATUS_NO_MEMORY;
        async->buffer  = buffer;
        async->size    = length;

        SERVER_START_REQ( get_volume_info )
        {
            req->async = server_async( handle, &async->io, NULL, NULL, NULL, iosb_client_ptr(io) );
            req->handle = wine_server_obj_handle( handle );
            req->info_class = info_class;
            wine_server_set_reply( req, buffer, length );
            status = wine_server_call( req );
            if (status != STATUS_PENDING)
            {
                io->Status = status;
                io->Information = wine_server_reply_size( reply );
            }
            wait_handle = wine_server_ptr_handle( reply->wait );
        }
        SERVER_END_REQ;
        if (status != STATUS_PENDING) free( async );
        if (wait_handle) status = wait_async( wait_handle, FALSE );
        return status;
    }
    else if (status) return io->Status = status;

    io->Information = 0;

    switch( info_class )
    {
    case FileFsLabelInformation:
        FIXME( "%p: label info not supported\n", handle );
        status = STATUS_NOT_IMPLEMENTED;
        break;

    case FileFsSizeInformation:
        if (length < sizeof(FILE_FS_SIZE_INFORMATION))
            status = STATUS_BUFFER_TOO_SMALL;
        else
        {
            FILE_FS_SIZE_INFORMATION *info = buffer;
            FILE_FS_FULL_SIZE_INFORMATION full_info;

            if ((status = get_full_size_info(fd, &full_info)) == STATUS_SUCCESS)
            {
                info->TotalAllocationUnits = full_info.TotalAllocationUnits;
                info->AvailableAllocationUnits = full_info.CallerAvailableAllocationUnits;
                info->SectorsPerAllocationUnit = full_info.SectorsPerAllocationUnit;
                info->BytesPerSector = full_info.BytesPerSector;
                io->Information = sizeof(*info);
            }
        }
        break;

    case FileFsDeviceInformation:
        if (length < sizeof(FILE_FS_DEVICE_INFORMATION))
            status = STATUS_BUFFER_TOO_SMALL;
        else
        {
            FILE_FS_DEVICE_INFORMATION *info = buffer;

            if ((status = get_device_info( fd, info )) == STATUS_SUCCESS)
                io->Information = sizeof(*info);
        }
        break;

    case FileFsAttributeInformation:
    {
        static const WCHAR fatW[] = {'F','A','T'};
        static const WCHAR fat32W[] = {'F','A','T','3','2'};
        static const WCHAR ntfsW[] = {'N','T','F','S'};
        static const WCHAR cdfsW[] = {'C','D','F','S'};
        static const WCHAR udfW[] = {'U','D','F'};
        static const WCHAR exfatW[] = {'e','x','F','A','T'};

        FILE_FS_ATTRIBUTE_INFORMATION *info = buffer;
        struct mountmgr_unix_drive drive;
        enum mountmgr_fs_type fs_type = MOUNTMGR_FS_TYPE_NTFS;

        if (length < sizeof(FILE_FS_ATTRIBUTE_INFORMATION))
        {
            status = STATUS_INFO_LENGTH_MISMATCH;
            break;
        }

        if (!get_mountmgr_fs_info( handle, fd, &drive, sizeof(drive) )) fs_type = drive.fs_type;
        else
        {
            struct statfs stfs;

            if (!fstatfs( fd, &stfs ))
            {
#if defined(linux) && defined(HAVE_FSTATFS)
                switch (stfs.f_type)
                {
                case 0x9660:
                    fs_type = MOUNTMGR_FS_TYPE_ISO9660;
                    break;
                case 0x15013346:
                    fs_type = MOUNTMGR_FS_TYPE_UDF;
                    break;
                case 0x4d44:
                    fs_type = MOUNTMGR_FS_TYPE_FAT32;
                    break;
                case 0x2011bab0:
                    fs_type = MOUNTMGR_FS_TYPE_EXFAT;
                    break;
                }
#elif defined(__FreeBSD__) || defined(__FreeBSD_kernel__) || defined(__OpenBSD__) || defined(__DragonFly__) || defined(__APPLE__)
                if (!strcmp( stfs.f_fstypename, "cd9660" ))
                    fs_type = MOUNTMGR_FS_TYPE_ISO9660;
                else if (!strcmp( stfs.f_fstypename, "udf" ))
                    fs_type = MOUNTMGR_FS_TYPE_UDF;
                else if (!strcmp( stfs.f_fstypename, "msdos" )) /* FreeBSD < 5, Apple */
                    fs_type = MOUNTMGR_FS_TYPE_FAT32;
                else if (!strcmp( stfs.f_fstypename, "msdosfs" )) /* FreeBSD >= 5 */
                    fs_type = MOUNTMGR_FS_TYPE_FAT32;
#endif
            }
        }

        switch (fs_type)
        {
        case MOUNTMGR_FS_TYPE_ISO9660:
            info->FileSystemAttributes = FILE_READ_ONLY_VOLUME;
            info->MaximumComponentNameLength = 221;
            info->FileSystemNameLength = min( sizeof(cdfsW), length - offsetof( FILE_FS_ATTRIBUTE_INFORMATION, FileSystemName ) );
            memcpy(info->FileSystemName, cdfsW, info->FileSystemNameLength);
            break;
        case MOUNTMGR_FS_TYPE_UDF:
            info->FileSystemAttributes = FILE_READ_ONLY_VOLUME | FILE_UNICODE_ON_DISK | FILE_CASE_SENSITIVE_SEARCH;
            info->MaximumComponentNameLength = 255;
            info->FileSystemNameLength = min( sizeof(udfW), length - offsetof( FILE_FS_ATTRIBUTE_INFORMATION, FileSystemName ) );
            memcpy(info->FileSystemName, udfW, info->FileSystemNameLength);
            break;
        case MOUNTMGR_FS_TYPE_FAT:
            info->FileSystemAttributes = FILE_CASE_PRESERVED_NAMES; /* FIXME */
            info->MaximumComponentNameLength = 255;
            info->FileSystemNameLength = min( sizeof(fatW), length - offsetof( FILE_FS_ATTRIBUTE_INFORMATION, FileSystemName ) );
            memcpy(info->FileSystemName, fatW, info->FileSystemNameLength);
            break;
        case MOUNTMGR_FS_TYPE_FAT32:
            info->FileSystemAttributes = FILE_CASE_PRESERVED_NAMES; /* FIXME */
            info->MaximumComponentNameLength = 255;
            info->FileSystemNameLength = min( sizeof(fat32W), length - offsetof( FILE_FS_ATTRIBUTE_INFORMATION, FileSystemName ) );
            memcpy(info->FileSystemName, fat32W, info->FileSystemNameLength);
            break;
        case MOUNTMGR_FS_TYPE_EXFAT:
            info->FileSystemAttributes = FILE_CASE_PRESERVED_NAMES | FILE_UNICODE_ON_DISK;
            info->MaximumComponentNameLength = 255;
            info->FileSystemNameLength = min( sizeof(exfatW), length - offsetof( FILE_FS_ATTRIBUTE_INFORMATION, FileSystemName ) );
            memcpy(info->FileSystemName, exfatW, info->FileSystemNameLength);
            break;
        default:
            info->FileSystemAttributes = FILE_CASE_PRESERVED_NAMES | FILE_PERSISTENT_ACLS |
                                         FILE_SUPPORTS_OPEN_BY_FILE_ID;
            info->MaximumComponentNameLength = 255;
            info->FileSystemNameLength = min( sizeof(ntfsW), length - offsetof( FILE_FS_ATTRIBUTE_INFORMATION, FileSystemName ) );
            memcpy(info->FileSystemName, ntfsW, info->FileSystemNameLength);
            break;
        }

        io->Information = offsetof( FILE_FS_ATTRIBUTE_INFORMATION, FileSystemName ) + info->FileSystemNameLength;
        status = STATUS_SUCCESS;
        break;
    }

    case FileFsVolumeInformation:
    {
        FILE_FS_VOLUME_INFORMATION *info = buffer;
        ULONGLONG data[64];
        struct mountmgr_unix_drive *drive = (struct mountmgr_unix_drive *)data;

        if (length < sizeof(FILE_FS_VOLUME_INFORMATION))
        {
            status = STATUS_INFO_LENGTH_MISMATCH;
            break;
        }

        if (get_mountmgr_fs_info( handle, fd, drive, sizeof(data) ))
        {
            /* fall back to an empty reply rather than failing */
            info->VolumeCreationTime.QuadPart = 0;
            info->VolumeSerialNumber = 0;
            info->VolumeLabelLength = 0;
            info->SupportsObjects = FALSE;
        }
        else
        {
            const WCHAR *label = (WCHAR *)((char *)drive + drive->label_offset);
            info->VolumeCreationTime.QuadPart = 0; /* FIXME */
            info->VolumeSerialNumber = drive->serial;
            info->VolumeLabelLength = min( wcslen( label ) * sizeof(WCHAR),
                                           length - offsetof( FILE_FS_VOLUME_INFORMATION, VolumeLabel ) );
            info->SupportsObjects = (drive->fs_type == MOUNTMGR_FS_TYPE_NTFS);
            memcpy( info->VolumeLabel, label, info->VolumeLabelLength );
        }
        io->Information = offsetof( FILE_FS_VOLUME_INFORMATION, VolumeLabel ) + info->VolumeLabelLength;
        status = STATUS_SUCCESS;
        break;
    }

    case FileFsControlInformation:
        FIXME( "%p: control info not supported\n", handle );
        status = STATUS_NOT_IMPLEMENTED;
        break;

    case FileFsFullSizeInformation:
        if (length < sizeof(FILE_FS_FULL_SIZE_INFORMATION))
            status = STATUS_BUFFER_TOO_SMALL;
        else
        {
            FILE_FS_FULL_SIZE_INFORMATION *info = buffer;
            if ((status = get_full_size_info(fd, info)) == STATUS_SUCCESS)
                io->Information = sizeof(*info);
        }
        break;

    case FileFsFullSizeInformationEx:
        if (length < sizeof(FILE_FS_FULL_SIZE_INFORMATION_EX))
            status = STATUS_BUFFER_TOO_SMALL;
        else
        {
            FILE_FS_FULL_SIZE_INFORMATION_EX *info = buffer;
            if ((status = get_full_size_info_ex(fd, info)) == STATUS_SUCCESS)
                io->Information = sizeof(*info);
        }
        break;

    case FileFsObjectIdInformation:
        FIXME( "%p: object id info not supported\n", handle );
        status = STATUS_NOT_IMPLEMENTED;
        break;

    case FileFsMaximumInformation:
        FIXME( "%p: maximum info not supported\n", handle );
        status = STATUS_NOT_IMPLEMENTED;
        break;

    default:
        status = STATUS_INVALID_PARAMETER;
        break;
    }
    if (needs_close) close( fd );
    return io->Status = status;
}


static NTSTATUS set_volume_label( HANDLE handle, const FILE_FS_LABEL_INFORMATION *info )
{
    ULONGLONG data[64];
    struct mountmgr_unix_drive *drive = (struct mountmgr_unix_drive *)data;
    size_t len = info->VolumeLabelLength / sizeof(WCHAR);
    const char *mount_point;
    int fd, needs_close;
    NTSTATUS status;
    char *path, *labelA;

    if ((status = server_get_unix_fd( handle, 0, &fd, &needs_close, NULL, NULL )))
        return status;

    if ((status = get_mountmgr_fs_info( handle, fd, drive, sizeof(data) )))
    {
        if (needs_close) close( fd );
        return status;
    }
    mount_point = (const char *)data + drive->mount_point_offset;

    if (needs_close) close( fd );

    if (drive->fs_type != MOUNTMGR_FS_TYPE_NTFS)
        return STATUS_ACCESS_DENIED;

    if (mount_point[0] == '/')
        asprintf( &path, "%s/.windows-label", mount_point );
    else
        asprintf( &path, "%s/dosdevices/%s/.windows-label", config_dir, mount_point );
    fd = open( path, O_WRONLY | O_CREAT | O_TRUNC, 0666 );
    free( path );
    if (fd < 0)
        return errno_to_status( errno );
    labelA = malloc( len * 3 + 1 );
    len = ntdll_wcstoumbs( info->VolumeLabel, len, labelA, len * 3, FALSE );
    write( fd, labelA, len );
    free( labelA );
    close( fd );
    return STATUS_SUCCESS;
}


/******************************************************************************
 *              NtSetVolumeInformationFile   (NTDLL.@)
 */
NTSTATUS WINAPI NtSetVolumeInformationFile( HANDLE handle, IO_STATUS_BLOCK *io, void *info,
                                            ULONG length, FS_INFORMATION_CLASS class )
{
    NTSTATUS status;

    TRACE( "handle %p length %u class %#x\n", handle, length, class );

    switch (class)
    {
    case FileFsLabelInformation:
        status = set_volume_label( handle, info );
        break;

    default:
        FIXME("class %#x not handled\n", class);
        status = STATUS_SUCCESS;
        break;
    }
    io->Status = status;
    if (!status) io->Information = 0;
    return status;
}


/******************************************************************
 *           NtQueryEaFile   (NTDLL.@)
 */
NTSTATUS WINAPI NtQueryEaFile( HANDLE handle, IO_STATUS_BLOCK *io, void *buffer, ULONG length,
                               BOOLEAN single_entry, void *list, ULONG list_len,
                               ULONG *index, BOOLEAN restart )
{
    int fd, needs_close;
    NTSTATUS status;

    FIXME( "(%p,%p,%p,%d,%d,%p,%d,%p,%d) semi-stub\n",
           handle, io, buffer, length, single_entry, list, list_len, index, restart );

    if ((status = server_get_unix_fd( handle, 0, &fd, &needs_close, NULL, NULL )))
        return status;

    if (buffer && length)
        memset( buffer, 0, length );

    if (needs_close) close( fd );
    return STATUS_NO_EAS_ON_FILE;
}


/******************************************************************
 *           NtSetEaFile   (NTDLL.@)
 */
NTSTATUS WINAPI NtSetEaFile( HANDLE handle, IO_STATUS_BLOCK *io, void *buffer, ULONG length )
{
    FIXME( "(%p,%p,%p,%d) stub\n", handle, io, buffer, length );
    return STATUS_ACCESS_DENIED;
}


/* convert type information from server format; helper for NtQueryObject */
static void *put_object_type_info( OBJECT_TYPE_INFORMATION *p, struct object_type_info *info )
{
    const ULONG align = sizeof(DWORD_PTR) - 1;

    memset( p, 0, sizeof(*p) );
    p->TypeName.Buffer               = (WCHAR *)(p + 1);
    p->TypeName.Length               = info->name_len;
    p->TypeName.MaximumLength        = info->name_len + sizeof(WCHAR);
    p->TotalNumberOfObjects          = info->obj_count;
    p->TotalNumberOfHandles          = info->handle_count;
    p->HighWaterNumberOfObjects      = info->obj_max;
    p->HighWaterNumberOfHandles      = info->handle_max;
    p->TypeIndex                     = info->index + 2;
    p->GenericMapping.GenericRead    = info->mapping.read;
    p->GenericMapping.GenericWrite   = info->mapping.write;
    p->GenericMapping.GenericExecute = info->mapping.exec;
    p->GenericMapping.GenericAll     = info->mapping.all;
    p->ValidAccessMask               = info->valid_access;
    memcpy( p->TypeName.Buffer, info + 1, info->name_len );
    p->TypeName.Buffer[info->name_len / sizeof(WCHAR)] = 0;
    return (char *)(p + 1) + ((p->TypeName.MaximumLength + align) & ~align);
}

/**************************************************************************
 *           NtQueryObject   (NTDLL.@)
 */
NTSTATUS WINAPI NtQueryObject( HANDLE handle, OBJECT_INFORMATION_CLASS info_class,
                               void *ptr, ULONG len, ULONG *used_len )
{
    unsigned int status;

    handle = wexkey_underlying( handle );  /* a virtualized key (system tier T2b) */

    TRACE("(%p,0x%08x,%p,0x%08x,%p)\n", handle, info_class, ptr, len, used_len);

    if (used_len) *used_len = 0;

    switch (info_class)
    {
    case ObjectBasicInformation:
    {
        OBJECT_BASIC_INFORMATION *p = ptr;

        if (len < sizeof(*p)) return STATUS_INFO_LENGTH_MISMATCH;

        SERVER_START_REQ( get_object_info )
        {
            req->handle = wine_server_obj_handle( handle );
            status = wexkey_server_call( req, handle, &req->handle );
            if (status == STATUS_SUCCESS)
            {
                memset( p, 0, sizeof(*p) );
                p->GrantedAccess = reply->access;
                p->PointerCount = reply->ref_count;
                p->HandleCount = reply->handle_count;
                if (used_len) *used_len = sizeof(*p);
            }
        }
        SERVER_END_REQ;
        break;
    }

    case ObjectNameInformation:
    {
        OBJECT_NAME_INFORMATION *p = ptr;

        SERVER_START_REQ( get_object_name )
        {
            req->handle = wine_server_obj_handle( handle );
            if (len > sizeof(*p) + sizeof(WCHAR))
                wine_server_set_reply( req, p + 1, len - sizeof(*p) - sizeof(WCHAR) );
            status = wexkey_server_call( req, handle, &req->handle );
            if (status == STATUS_SUCCESS)
            {
                if (!reply->total)  /* no name */
                {
                    if (len < sizeof(*p)) status = STATUS_INFO_LENGTH_MISMATCH;
                    else memset( p, 0, sizeof(*p) );
                    if (used_len) *used_len = sizeof(*p);
                }
                else
                {
                    ULONG res = wine_server_reply_size( reply );
                    p->Name.Buffer = (WCHAR *)(p + 1);
                    p->Name.Length = res;
                    p->Name.MaximumLength = res + sizeof(WCHAR);
                    p->Name.Buffer[res / sizeof(WCHAR)] = 0;
                    if (used_len) *used_len = sizeof(*p) + p->Name.MaximumLength;
                }
            }
            else if (status == STATUS_INFO_LENGTH_MISMATCH || status == STATUS_BUFFER_OVERFLOW)
            {
                if (len < sizeof(*p)) status = STATUS_INFO_LENGTH_MISMATCH;
                if (used_len) *used_len = sizeof(*p) + reply->total + sizeof(WCHAR);
            }
        }
        SERVER_END_REQ;
        break;
    }

    case ObjectTypeInformation:
    {
        OBJECT_TYPE_INFORMATION *p = ptr;
        char buffer[sizeof(struct object_type_info) + 64];
        struct object_type_info *info = (struct object_type_info *)buffer;

        SERVER_START_REQ( get_object_type )
        {
            req->handle = wine_server_obj_handle( handle );
            wine_server_set_reply( req, buffer, sizeof(buffer) );
            status = wexkey_server_call( req, handle, &req->handle );
        }
        SERVER_END_REQ;
        if (status) break;
        if (sizeof(*p) + info->name_len + sizeof(WCHAR) <= len)
        {
            put_object_type_info( p, info );
            if (used_len) *used_len = sizeof(*p) + p->TypeName.MaximumLength;
        }
        else
        {
            if (used_len) *used_len = sizeof(*p) + info->name_len + sizeof(WCHAR);
            status = STATUS_INFO_LENGTH_MISMATCH;
        }
        break;
    }

    case ObjectTypesInformation:
    {
        OBJECT_TYPES_INFORMATION *types = ptr;
        OBJECT_TYPE_INFORMATION *p;
        struct object_type_info *buffer;
        /* assume at most 32 types, with an average 16-char name */
        UINT size = 32 * (sizeof(struct object_type_info) + 16 * sizeof(WCHAR));
        UINT i, count, pos, total, align = sizeof(DWORD_PTR) - 1;

        buffer = malloc( size );
        SERVER_START_REQ( get_object_types )
        {
            wine_server_set_reply( req, buffer, size );
            status = wine_server_call( req );
            count = reply->count;
        }
        SERVER_END_REQ;
        if (!status)
        {
            if (len >= sizeof(*types)) types->NumberOfTypes = count;
            total = (sizeof(*types) + align) & ~align;
            p = (OBJECT_TYPE_INFORMATION *)((char *)ptr + total);
            for (i = pos = 0; i < count; i++)
            {
                struct object_type_info *info = (struct object_type_info *)((char *)buffer + pos);
                pos += sizeof(*info) + ((info->name_len + 3) & ~3);
                total += sizeof(*p) + ((info->name_len + sizeof(WCHAR) + align) & ~align);
                if (total <= len) p = put_object_type_info( p, info );
            }
            if (used_len) *used_len = total;
            if (total > len) status = STATUS_INFO_LENGTH_MISMATCH;
        }
        else if (status == STATUS_BUFFER_OVERFLOW) FIXME( "size %u too small\n", size );

        free( buffer );
        break;
    }

    case ObjectHandleFlagInformation:
    {
        OBJECT_HANDLE_FLAG_INFORMATION* p = ptr;

        if (len < sizeof(*p)) return STATUS_INVALID_BUFFER_SIZE;

        SERVER_START_REQ( set_handle_info )
        {
            req->handle = wine_server_obj_handle( handle );
            req->flags  = 0;
            req->mask   = 0;
            status = wine_server_call( req );
            if (status == STATUS_SUCCESS)
            {
                p->Inherit = (reply->old_flags & HANDLE_FLAG_INHERIT) != 0;
                p->ProtectFromClose = (reply->old_flags & HANDLE_FLAG_PROTECT_FROM_CLOSE) != 0;
                if (used_len) *used_len = sizeof(*p);
            }
        }
        SERVER_END_REQ;
        break;
    }

    default:
        FIXME("Unsupported information class %u\n", info_class);
        status = STATUS_NOT_IMPLEMENTED;
        break;
    }
    return status;
}


/**************************************************************************
 *           NtSetInformationObject   (NTDLL.@)
 */
NTSTATUS WINAPI NtSetInformationObject( HANDLE handle, OBJECT_INFORMATION_CLASS info_class,
                                        void *ptr, ULONG len )
{
    unsigned int status;

    TRACE("(%p,0x%08x,%p,0x%08x)\n", handle, info_class, ptr, len);

    switch (info_class)
    {
    case ObjectHandleFlagInformation:
    {
        OBJECT_HANDLE_FLAG_INFORMATION* p = ptr;

        if (len < sizeof(*p)) return STATUS_INVALID_BUFFER_SIZE;

        SERVER_START_REQ( set_handle_info )
        {
            req->handle = wine_server_obj_handle( handle );
            req->mask   = HANDLE_FLAG_INHERIT | HANDLE_FLAG_PROTECT_FROM_CLOSE;
            if (p->Inherit) req->flags |= HANDLE_FLAG_INHERIT;
            if (p->ProtectFromClose) req->flags |= HANDLE_FLAG_PROTECT_FROM_CLOSE;
            status = wine_server_call( req );
        }
        SERVER_END_REQ;
    break;
    }

    default:
        FIXME("Unsupported information class %u\n", info_class);
        status = STATUS_NOT_IMPLEMENTED;
        break;
    }
    return status;
}


/******************************************************************************
 *              wine_create_symlink (Unix implementation)
 */
NTSTATUS unixcall_wine_create_symlink( void *args )
{
    struct wine_create_symlink_params *params = args;
    static const WCHAR dos_unix_prefixW[] = {'\\','\\','?','\\','u','n','i','x'};
    char *unix_link = NULL, *unix_target = NULL;
    NTSTATUS status;
    struct stat st;
    char buf[PATH_MAX];
    ssize_t len;
    int i;

    if (!params->target || !params->link) return STATUS_INVALID_PARAMETER;

    /* Parse target: if it starts with \??\unix or \\?\unix, extract the unix path directly */
    if (!wcsncmp( params->target, unix_prefixW, ARRAY_SIZE(unix_prefixW) ) ||
        !wcsncmp( params->target, dos_unix_prefixW, ARRAY_SIZE(dos_unix_prefixW) ))
    {
        const WCHAR *src = params->target + 8;
        int target_len = wcslen( src );
        if (!(unix_target = malloc( target_len + 1 ))) return STATUS_NO_MEMORY;
        for (i = 0; i < target_len; i++)
            unix_target[i] = (src[i] == '\\') ? '/' : (char)src[i];
        unix_target[target_len] = 0;
    }
    else
    {
        status = ntdll_get_unix_file_name( params->target, &unix_target, FILE_OPEN );
        if (status && status != STATUS_NO_SUCH_FILE) return status;
    }

    status = ntdll_get_unix_file_name( params->link, &unix_link, FILE_OPEN_IF );
    if (status && status != STATUS_NO_SUCH_FILE)
    {
        free( unix_target );
        return status;
    }

    if (unix_target)
    {
        char canonical_target[PATH_MAX];
        if (realpath( unix_target, canonical_target ))
        {
            free( unix_target );
            if (!(unix_target = strdup( canonical_target )))
            {
                free( unix_link );
                return STATUS_NO_MEMORY;
            }
        }
    }

    if (lstat( unix_link, &st ) == 0)
    {
        if (S_ISLNK( st.st_mode ))
        {
            len = readlink( unix_link, buf, sizeof(buf) - 1 );
            if (len != -1)
            {
                buf[len] = 0;
                if (!strcmp( buf, unix_target ))
                {
                    free( unix_target );
                    free( unix_link );
                    return STATUS_SUCCESS;
                }
            }
        }
        unlink( unix_link );
    }

    if (symlink( unix_target, unix_link ) == -1)
        status = errno_to_status( errno );
    else
        status = STATUS_SUCCESS;

    free( unix_target );
    free( unix_link );
    return status;
}

#ifdef _WIN64
NTSTATUS wow64_wine_create_symlink( void *args )
{
    struct wine_create_symlink_params32 *params32 = args;
    struct wine_create_symlink_params params =
    {
        ULongToPtr( params32->target ),
        ULongToPtr( params32->link )
    };
    return unixcall_wine_create_symlink( &params );
}
#endif
