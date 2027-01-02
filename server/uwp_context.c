/*
 * Package context of a token (WineExplorer UWP compatibility)
 *
 * Copyright (C) 2026 WineExplorer contributors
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
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windef.h"
#include "winternl.h"

#include "object.h"
#include "file.h"
#include "request.h"
#include "sysrun.h"
#include "thread.h"
#include "uwp_context.h"
#include "wine/wex_appx_record.h"   /* the record grammar, shared with the app-service broker */

#define CATALOG_DIR      "appx-catalog"     /* the records, in the prefix directory */
/* the records of the framework packages: the machine's catalog, on drive C: (the users' own cannot publish them) */
#define MACHINE_CATALOG_DIR WEX_RECORD_MACHINE_CATALOG_UNIX
#define DRIVE_C_DIR      "dosdevices/c:"    /* the packages, anywhere on drive C: */
#define RECORD_SUFFIX    ".wexappx"
#define FULL_NAME_MAX    WEX_RECORD_FULL_NAME_MAX
#define APP_ID_MAX       WEX_RECORD_APP_ID_MAX
#define REL_PATH_MAX     WEX_RECORD_REL_PATH_MAX

struct uwp_context
{
    unsigned int             refcount;
    dev_t                    exe_dev;   /* the executable of the application */
    ino_t                    exe_ino;
    struct uwp_context_sizes sizes;
    data_size_t              total;     /* size of the strings that follow */
    /* WCHAR data[] */
};

/* a package full name is Name_Version_Architecture_ResourceId_PublisherId: the header's grammar decides
 * (wex_record_valid_full_name); return the length of the name and the offset of the publisher id, or 0 when it is
 * not one */
static int split_full_name( const char *name, size_t len, size_t *name_len, size_t *publisher )
{
    WCHAR buffer[FULL_NAME_MAX];
    struct wex_record_field field = { buffer, len };
    size_t i;

    if (!len || len > FULL_NAME_MAX) return 0;
    /* a byte over 0x7f is no name character, as a WCHAR either */
    for (i = 0; i < len; i++) buffer[i] = (unsigned char)name[i];
    if (!wex_record_valid_full_name( &field )) return 0;
    for (i = 0; name[i] != '_'; i++) ;
    *name_len = i;
    for (i = len - 1; name[i] != '_'; i--) ;
    *publisher = i + 1;
    return 1;
}

/* Open a regular file below a directory of the prefix (dir itself may be a link, as dosdevices/c: is); a symbolic
 * link in any component below it is refused. The walk opens each directory relative to the descriptor of the one
 * before (O_DIRECTORY | O_NOFOLLOW), never by a path string, so nothing can be swapped between a check and its use.
 * -1 with errno set on failure: ENOENT or ENOTDIR when nothing is there, anything else (ELOOP for a link, EACCES,
 * EINVAL for a directory or another file type, a "." or ".." component) when something is there that cannot be
 * read as a file. */
static int open_prefix_file( const char *dir, const char *name, struct stat *st )
{
    char component[256];
    const char *pos = name, *slash;
    int dir_fd, fd, err;
    struct stat link_st;

    if (strlen( name ) > FULL_NAME_MAX + 2 * REL_PATH_MAX + 16)
    {
        errno = ENAMETOOLONG;
        return -1;
    }
    if ((dir_fd = openat( config_dir_fd, dir, O_RDONLY | O_DIRECTORY | O_NONBLOCK | O_CLOEXEC )) == -1) return -1;
    for (;;)
    {
        size_t len;

        slash = strchr( pos, '/' );
        len = slash ? (size_t)(slash - pos) : strlen( pos );
        if (!len || len >= sizeof(component))
        {
            close( dir_fd );
            errno = !len ? EINVAL : ENAMETOOLONG;
            return -1;
        }
        memcpy( component, pos, len );
        component[len] = 0;
        if (!strcmp( component, "." ) || !strcmp( component, ".." ))
        {
            close( dir_fd );
            errno = EINVAL;
            return -1;
        }
        if (!slash) break;
        fd = openat( dir_fd, component, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC );
        if (fd == -1)
        {
            /* a link to a directory may give ENOTDIR here: it is something that is there, refused as a link */
            err = errno;
            if (!fstatat( dir_fd, component, &link_st, AT_SYMLINK_NOFOLLOW ) && S_ISLNK( link_st.st_mode )) err = ELOOP;
            close( dir_fd );
            errno = err;
            return -1;
        }
        close( dir_fd );
        dir_fd = fd;
        pos = slash + 1;
    }
    fd = openat( dir_fd, component, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC );
    err = errno;
    close( dir_fd );
    errno = err;
    if (fd == -1) return -1;
    if (fstat( fd, st ) || !S_ISREG( st->st_mode ))
    {
        close( fd );
        errno = EINVAL;
        return -1;
    }
    return fd;
}

/* Open the executable of a package, PATH on drive C:. On an installed machine the C:\Program Files of a user's prefix is
 * a link into the machine root, which the walk above refuses. A package of the MACHINE's catalog, whose root is the fixed
 * store there (wex_record_machine_root), is therefore looked up in the machine root itself, without a link on the way
 * and wherever the user's own link leads. A user's package, and any package without a machine root: from the prefix.
 * The machine's catalog itself is read through the user's drive C:, on purpose, as kernelbase, wexappx and the app-service
 * broker read it (one view). That is no boundary: who redirects it gains nothing over the user's own catalog, which comes
 * first anyway, and the files have to be in the real store. To be looked at again when packages run in containers. */
static int open_package_file( int machine, const char *path, struct stat *st )
{
    char dir[PATH_MAX];

    if (!machine || !sysrun_machine_root()) return open_prefix_file( DRIVE_C_DIR, path, st );
    if ((unsigned int)snprintf( dir, sizeof(dir), "%s/drive_c", sysrun_machine_root() ) >= sizeof(dir))
    {
        errno = ENAMETOOLONG;
        return -1;
    }
    return open_prefix_file( dir, path, st );   /* an absolute path: not relative to the prefix */
}

/* read the record of a package; returns its text and length in characters */
static WCHAR *read_record( const char *catalog, const char *full_name, size_t *ret_len )
{
    char name[FULL_NAME_MAX + sizeof(RECORD_SUFFIX)];
    struct stat st;
    WCHAR *text;
    size_t size, done = 0;
    int fd;

    snprintf( name, sizeof(name), "%s%s", full_name, RECORD_SUFFIX );
    if ((fd = open_prefix_file( catalog, name, &st )) == -1)
    {
        /* only a record that is not there is "not installed"; one that is there but cannot be read as a file (a
         * link, a directory, no access) is corrupt, so that a dependency fails closed (review N2) */
        set_error( errno == ENOENT || errno == ENOTDIR ? STATUS_NOT_FOUND : STATUS_FILE_CORRUPT_ERROR );
        return NULL;
    }
    if (st.st_size <= 0 || st.st_size > WEX_RECORD_MAX_BYTES || (st.st_size & 1))
    {
        close( fd );
        set_error( STATUS_FILE_CORRUPT_ERROR );
        return NULL;
    }
    size = st.st_size;
    if (!(text = mem_alloc( size )))
    {
        close( fd );
        return NULL;
    }
    while (done < size)
    {
        ssize_t n = read( fd, (char *)text + done, size - done );
        if (n <= 0) break;
        done += n;
    }
    close( fd );
    if (done != size)
    {
        free( text );
        set_error( STATUS_FILE_CORRUPT_ERROR );
        return NULL;
    }
    *ret_len = size / sizeof(WCHAR);
    return text;
}

/* a package full name (ASCII) as a record field, in buffer */
static struct wex_record_field full_name_field( const char *full_name, size_t full_len, WCHAR buffer[FULL_NAME_MAX] )
{
    struct wex_record_field field = { buffer, full_len };
    size_t i;

    for (i = 0; i < full_len; i++) buffer[i] = (unsigned char)full_name[i];
    return field;
}

/* the package that counts of several registered ones of a family (wex_record_pick: one takes the place of the others and was
 * cut off before they were gone), or -1. A record that cannot be read or is corrupt replaces nobody. */
static int pick_version( const char *catalog, char names[][FULL_NAME_MAX + 1], unsigned int count )
{
    unsigned char replaced[WEX_RECORD_VERSIONS_MAX] = { 0 };
    struct wex_record_field name, other, root, root_rel;
    WCHAR name_buffer[FULL_NAME_MAX], other_buffer[FULL_NAME_MAX], *text;
    unsigned int i, j;
    size_t len;

    for (i = 0; i < count; i++)
    {
        if (!(text = read_record( catalog, names[i], &len ))) continue;
        name = full_name_field( names[i], strlen( names[i] ), name_buffer );
        if (wex_record_check( text, len, &name, &root, &root_rel ))
        {
            for (j = 0; j < count; j++)
            {
                if (j == i) continue;
                other = full_name_field( names[j], strlen( names[j] ), other_buffer );
                if (wex_record_replaces( text, len, &other )) replaced[j] = 1;
            }
        }
        free( text );
    }
    return wex_record_pick( replaced, count );
}

/* find the one published package of a family; returns the length of its full name, 0 with the error set */
static size_t find_package( const char *catalog, const struct wex_record_field *family, char full_name[FULL_NAME_MAX + 1] )
{
    const size_t suffix_len = sizeof(RECORD_SUFFIX) - 1;
    char names[WEX_RECORD_VERSIONS_MAX][FULL_NAME_MAX + 1];
    struct dirent *de;
    unsigned int found = 0;
    int pick;
    DIR *dir = NULL;
    int fd;

    if ((fd = openat( config_dir_fd, catalog, O_RDONLY | O_DIRECTORY | O_CLOEXEC )) == -1 ||
        !(dir = fdopendir( fd )))
    {
        if (fd != -1) close( fd );
        set_error( STATUS_NOT_FOUND );
        return 0;
    }
    while ((de = readdir( dir )))
    {
        size_t len = strlen( de->d_name ), name_len, publisher, i;

        if (len <= suffix_len || strcmp( de->d_name + len - suffix_len, RECORD_SUFFIX )) continue;
        len -= suffix_len;
        if (!split_full_name( de->d_name, len, &name_len, &publisher )) continue;
        /* the family name is Name_PublisherId */
        if (family->len != name_len + 1 + len - publisher) continue;
        for (i = 0; i < name_len; i++)
            if (wex_record_lower( family->str[i] ) != wex_record_lower( (unsigned char)de->d_name[i] )) break;
        if (i < name_len || family->str[name_len] != '_') continue;
        if (!wex_record_equal_ascii( family->str + name_len + 1, len - publisher, de->d_name + publisher, len - publisher ))
            continue;
        if (found == WEX_RECORD_VERSIONS_MAX)   /* each may be large, and a user can put there as many as he likes */
        {
            closedir( dir );
            set_error( STATUS_OBJECT_NAME_COLLISION );
            return 0;
        }
        memcpy( names[found], de->d_name, len );
        names[found++][len] = 0;
    }
    closedir( dir );
    if (!found)
    {
        set_error( STATUS_NOT_FOUND );
        return 0;
    }
    if ((pick = found == 1 ? 0 : pick_version( catalog, names, found )) == -1)
    {
        /* several packages of the family, and nothing says which one is meant */
        set_error( STATUS_OBJECT_NAME_COLLISION );
        return 0;
    }
    if (found > 1) clear_error();   /* what reading another one's record has left */
    strcpy( full_name, names[pick] );
    return strlen( full_name );
}

static void append_ascii( WCHAR **pos, const char *str, size_t len )
{
    size_t i;

    for (i = 0; i < len; i++) *(*pos)++ = (unsigned char)str[i];
}

static void append_field( WCHAR **pos, const struct wex_record_field *field )
{
    memcpy( *pos, field->str, field->len * sizeof(WCHAR) );
    *pos += field->len;
}

/* the package directory of a record: a path on drive C: whose last component is the package full name */
static int valid_root( const struct wex_record_field *root, const char *full_name, size_t full_len, struct wex_record_field *root_rel )
{
    WCHAR buffer[FULL_NAME_MAX];
    struct wex_record_field name = full_name_field( full_name, full_len, buffer );

    return wex_record_valid_root( root, &name, root_rel );
}

/* does the record hold a class line for this class? */
static int record_has_class( const WCHAR *text, size_t len, const struct wex_record_field *id )
{
    const WCHAR *pos = text, *end = text + len;
    struct wex_record_field fields[4];
    int ret;

    while ((ret = wex_record_next_line( &pos, end, fields )) > 0)
        if (ret == 3 && wex_record_is_keyword( &fields[0], "class" ) && wex_record_equal_field( &fields[1], id )) return 1;
    return 0;
}

static size_t wide_len( const WCHAR *str )
{
    size_t len = 0;

    while (str[len]) len++;
    return len;
}

/* does a class table (class, NUL, path, NUL, ...) hold this class? */
static int table_has_class( const WCHAR *table, size_t count, const struct wex_record_field *id )
{
    const WCHAR *ptr = table, *end = table + count;

    while (ptr < end)
    {
        size_t class_len = wide_len( ptr );

        if (class_len == id->len && !memcmp( ptr, id->str, class_len * sizeof(WCHAR) )) return 1;
        ptr += class_len + 1;
        ptr += wide_len( ptr ) + 1;
    }
    return 0;
}

/* Append the classes of one framework record to a class table, each path made absolute with the directory of the
 * package. Nothing is appended (and 0 returned) when the record is not a framework's, is malformed, or the table
 * would grow beyond the limit; *used (in characters) is then unchanged. */
static int append_framework_classes( WCHAR **table, size_t *used, size_t *capacity, size_t limit,
                                     const char *full_name, size_t full_len, const WCHAR *own, size_t own_len,
                                     const WCHAR *text, size_t text_len )
{
    const WCHAR *pos = text, *end = text + text_len, *scan;
    struct wex_record_field fields[4], root, root_rel;
    int ret, framework = 0;
    size_t start = *used;

    if (wex_record_next_line( &pos, end, fields ) != 1 ||
        !wex_record_equal_ascii( fields[0].str, fields[0].len, WEX_RECORD_MAGIC, sizeof(WEX_RECORD_MAGIC) - 1 )) return 0;
    if (wex_record_next_line( &pos, end, fields ) != 2 || !wex_record_is_keyword( &fields[0], "root" )) return 0;
    root = fields[1];
    if (!valid_root( &root, full_name, full_len, &root_rel )) return 0;

    /* a record counts as a framework only by its own "framework 1" line; the classes of any other package stay out */
    for (scan = pos; (ret = wex_record_next_line( &scan, end, fields )) > 0;)
        if (wex_record_is_keyword( &fields[0], "framework" ) && ret == 2 && fields[1].len == 1 && fields[1].str[0] == '1') framework = 1;
    if (ret < 0 || !framework) return 0;

    while ((ret = wex_record_next_line( &pos, end, fields )) > 0)
    {
        size_t need;

        if (!wex_record_is_keyword( &fields[0], "class" )) continue;
        if (ret != 3 || !wex_record_valid_class_id( &fields[1] ) || !wex_record_valid_relative_path( &fields[2] )) goto fail;
        if (record_has_class( own, own_len, &fields[1] ) || table_has_class( *table, *used, &fields[1] )) continue;
        need = fields[1].len + 1 + root.len + 1 + fields[2].len + 1;
        if ((*used + need) * sizeof(WCHAR) > limit) goto fail;
        if (*used + need > *capacity)
        {
            size_t size = *capacity * 2 > *used + need + 1024 ? *capacity * 2 : *used + need + 1024;
            WCHAR *new = realloc( *table, size * sizeof(WCHAR) );

            if (!new) goto fail;
            *table = new;
            *capacity = size;
        }
        memcpy( *table + *used, fields[1].str, fields[1].len * sizeof(WCHAR) );
        *used += fields[1].len;
        (*table)[(*used)++] = 0;
        memcpy( *table + *used, root.str, root.len * sizeof(WCHAR) );
        *used += root.len;
        (*table)[(*used)++] = '\\';
        memcpy( *table + *used, fields[2].str, fields[2].len * sizeof(WCHAR) );
        *used += fields[2].len;
        (*table)[(*used)++] = 0;
    }
    if (ret < 0) goto fail;
    return 1;

fail:
    *used = start;
    return 0;
}

/* The classes of the packages that a record depends on (its "dependency" lines), as a class table in a new buffer
 * (*ret_table, *count in characters; NULL when there are none). A dependency that is not installed, is not a
 * framework, or whose classes do not fit is left out; the package then starts without its classes. A dependency's
 * record that is installed but cannot be read, or fails wex_record_check, fails the whole context: the status is
 * returned (STATUS_FILE_CORRUPT_ERROR for a bad record), never a context without that framework. The machine's catalog
 * comes first; a package of the user may also depend on a framework that only the user has installed (an installer without
 * administrator rights brings its runtime so), a package of the machine may not. */
static unsigned int dependency_classes( const WCHAR *text, size_t text_len, size_t own_bytes, int machine, WCHAR **ret_table,
                                        size_t *count )
{
    const WCHAR *pos = text, *end = text + text_len;
    struct wex_record_field fields[4];
    WCHAR *table = NULL;
    size_t used = 0, capacity = 0;
    unsigned int status;
    int ret, deps = 0;

    *ret_table = NULL;
    *count = 0;
    wex_record_next_line( &pos, end, fields );   /* the magic line and the root line were checked */
    wex_record_next_line( &pos, end, fields );
    while ((ret = wex_record_next_line( &pos, end, fields )) > 0)
    {
        char name[FULL_NAME_MAX + 1];
        WCHAR name_buffer[FULL_NAME_MAX];
        struct wex_record_field dep_name, dep_root, dep_root_rel;
        size_t i, name_len, publisher, dep_len;
        WCHAR *dep_text;
        int dep_machine = 1;

        if (!wex_record_is_keyword( &fields[0], "dependency" ) || ret != 2) continue;
        if (++deps > UWP_MAX_DEPENDENCIES) break;
        if (!fields[1].len || fields[1].len > FULL_NAME_MAX) continue;
        for (i = 0; i < fields[1].len; i++) name[i] = (char)fields[1].str[i];
        name[i] = 0;
        if (!split_full_name( name, fields[1].len, &name_len, &publisher )) continue;
        if (!(dep_text = read_record( MACHINE_CATALOG_DIR, name, &dep_len )) && !machine && get_error() == STATUS_NOT_FOUND)
        {
            clear_error();
            dep_machine = 0;
            dep_text = read_record( CATALOG_DIR, name, &dep_len );
        }
        if (!dep_text)
        {
            if ((status = get_error()) != STATUS_NOT_FOUND) goto fail;
            clear_error();
            continue;
        }
        /* the same whole-record check as the package's own record (about 20 KB of stack; the server's is ample) */
        dep_name = full_name_field( name, fields[1].len, name_buffer );
        if (!wex_record_check( dep_text, dep_len, &dep_name, &dep_root, &dep_root_rel ) ||
            (dep_machine && !wex_record_machine_root( &dep_root, &dep_name )))   /* a machine package lives in WindowsApps only */
        {
            free( dep_text );
            status = STATUS_FILE_CORRUPT_ERROR;
            goto fail;
        }
        append_framework_classes( &table, &used, &capacity, UWP_CLASSES_MAX_BYTES - own_bytes, name, fields[1].len,
                                  text, text_len, dep_text, dep_len );
        free( dep_text );
    }
    if (!used)
    {
        free( table );
        return STATUS_SUCCESS;
    }
    *ret_table = table;
    *count = used;
    return STATUS_SUCCESS;

fail:
    free( table );
    return status;
}

/* the parameter group id of a "fulltrust" line: the text before the '=' of its fourth field, empty without one */
static struct wex_record_field fulltrust_group( const struct wex_record_field *fields, int count )
{
    struct wex_record_field group = { NULL, 0 };

    if (count < 4) return group;
    group.str = fields[3].str;
    while (group.len < fields[3].len && fields[3].str[group.len] != '=') group.len++;
    return group;
}

struct uwp_context *uwp_context_from_aumid( const WCHAR *aumid, data_size_t len, const WCHAR *group,
                                           data_size_t group_len )
{
    static const WCHAR fulltrust_entry[] = {'W','i','n','d','o','w','s','.','F','u','l','l','T','r','u','s','t',
                                            'A','p','p','l','i','c','a','t','i','o','n'};
    char full_name[FULL_NAME_MAX + 1], exe_path[2 * REL_PATH_MAX + 2];
    const char *catalog;
    struct wex_record_field family, app_id, fields[4], app = { NULL, 0 }, exe = { NULL, 0 }, entry = { NULL, 0 }, root, root_rel,
                            name_field, ft_exe = { NULL, 0 };
    size_t group_count = group_len / sizeof(WCHAR);
    WCHAR name_buffer[FULL_NAME_MAX];
    const WCHAR *pos, *end;
    struct uwp_context *ctx = NULL;
    size_t i, count = len / sizeof(WCHAR), full_len, name_len, publisher, text_len, classes = 0, dep_count;
    WCHAR *text, *out, *dep_classes;
    unsigned int dep_status;
    struct stat st;
    int fd, ret, machine = 0;

    /* FamilyName!ApplicationId */
    if (!count || (len & 1) || count > FULL_NAME_MAX + 1 + APP_ID_MAX) goto invalid;
    for (i = 0; i < count; i++) if (aumid[i] == '!') break;
    if (i == count) goto invalid;
    family.str = aumid;
    family.len = i;
    app_id.str = aumid + i + 1;
    app_id.len = count - i - 1;
    if (!family.len || !wex_record_valid_app_id( &app_id )) goto invalid;
    if (group && (group_len & 1)) goto invalid;
    for (i = 0; i < family.len; i++) if (!wex_record_name_char( family.str[i] ) && family.str[i] != '_') goto invalid;

    /* the user's own packages first, then those installed for every user (the machine catalog, which only an
     * administrator writes; the files of such a package are in C:\Program Files\WindowsApps) */
    catalog = CATALOG_DIR;
    if (!(full_len = find_package( catalog, &family, full_name )))
    {
        if (get_error() != STATUS_NOT_FOUND) return NULL;
        catalog = MACHINE_CATALOG_DIR;
        machine = 1;
        if (!(full_len = find_package( catalog, &family, full_name ))) return NULL;
        set_error( STATUS_SUCCESS );   /* the user's catalog had none: that error is not the answer */
    }
    if (!split_full_name( full_name, full_len, &name_len, &publisher )) goto invalid;
    if (!(text = read_record( catalog, full_name, &text_len ))) return NULL;

    /* A record that cannot be read completely is an error: it never counts as "no package". The whole record is
     * checked first (wex_appx_record.h: every line, then the declarations' agreement), so a record with any bad line
     * is corrupt for every application in it. */
    name_field = full_name_field( full_name, full_len, name_buffer );
    if (!wex_record_check( text, text_len, &name_field, &root, &root_rel )) goto corrupt;
    /* a package of the machine's catalog lives in C:\Program Files\WindowsApps, nowhere else: a record that puts its
     * root elsewhere (a folder a user controls) is corrupt */
    if (machine && !wex_record_machine_root( &root, &name_field )) goto corrupt;

    pos = text;
    end = text + text_len;
    wex_record_next_line( &pos, end, fields );   /* the magic */
    wex_record_next_line( &pos, end, fields );   /* the root */
    while ((ret = wex_record_next_line( &pos, end, fields )) > 0)
    {
        if (wex_record_is_keyword( &fields[0], "app" ))
        {
            /* application ids are unique in a good record */
            if (!wex_record_equal_field( &fields[1], &app_id )) continue;
            app = fields[1];
            exe = fields[2];
            if (ret == 4) entry = fields[3];
        }
        else if (group && wex_record_is_keyword( &fields[0], "fulltrust" ))
        {
            /* application ids ignore case; group ids are compared exactly, as Windows does (a group id in another
             * case is an unknown group). The record's own line names the executable, whatever the caller's
             * casing; one default and unique group ids per application in a good record. */
            struct wex_record_field line_group = fulltrust_group( fields, ret );
            size_t k;

            if (!wex_record_equal_field( &fields[1], &app_id ) || line_group.len != group_count) continue;
            for (k = 0; k < group_count; k++) if (line_group.str[k] != group[k]) break;
            if (k == group_count) ft_exe = fields[2];
        }
        else if (wex_record_is_keyword( &fields[0], "class" ))
            classes += (fields[1].len + fields[2].len + 2) * sizeof(WCHAR);
    }
    if (!app.str)
    {
        free( text );
        set_error( STATUS_NOT_FOUND );
        return NULL;
    }
    if (group)
    {
        /* the full-trust process: the application's identity (with the caller's casing of its id, as Windows
         * gives it), bound to the full-trust executable, which lies below the package root by the same rule as
         * an application's (a relative path without "." or ".." components, wex_record_valid_relative_path) */
        if (!ft_exe.str)
        {
            free( text );
            set_error( STATUS_INVALID_PARAMETER );   /* no such group, or no full-trust process at all */
            return NULL;
        }
        app = app_id;
        exe = ft_exe;
        entry.str = fulltrust_entry;
        entry.len = sizeof(fulltrust_entry) / sizeof(fulltrust_entry[0]);
    }

    /* the executable the application has to be started from */
    for (i = 0; i < root_rel.len; i++) exe_path[i] = root_rel.str[i] == '\\' ? '/' : (char)root_rel.str[i];
    exe_path[i] = '/';
    ret = i + 1;
    for (i = 0; i < exe.len; i++) exe_path[ret + i] = exe.str[i] == '\\' ? '/' : (char)exe.str[i];
    exe_path[ret + i] = 0;
    if ((fd = open_package_file( machine, exe_path, &st )) == -1)
    {
        free( text );
        set_error( STATUS_OBJECT_NAME_NOT_FOUND );
        return NULL;
    }
    close( fd );

    /* the classes of the package's dependencies follow its own */
    if ((dep_status = dependency_classes( text, text_len, classes, machine, &dep_classes, &dep_count )))
    {
        free( text );
        set_error( dep_status );
        return NULL;
    }
    classes += dep_count * sizeof(WCHAR);

    /* full name, family name (shorter than the full name), application id, root, executable, entry point, classes */
    if (!(ctx = mem_alloc( sizeof(*ctx) + (full_len * 2 + app.len + root.len + exe.len + entry.len) * sizeof(WCHAR) +
                           classes )))
    {
        free( dep_classes );
        free( text );
        return NULL;
    }
    ctx->refcount = 1;
    ctx->exe_dev = st.st_dev;
    ctx->exe_ino = st.st_ino;

    out = (WCHAR *)(ctx + 1);
    append_ascii( &out, full_name, full_len );
    ctx->sizes.full_name = full_len * sizeof(WCHAR);
    append_ascii( &out, full_name, name_len );
    append_ascii( &out, "_", 1 );
    append_ascii( &out, full_name + publisher, full_len - publisher );
    ctx->sizes.family_name = (name_len + 1 + full_len - publisher) * sizeof(WCHAR);
    append_field( &out, &app );
    ctx->sizes.app_id = app.len * sizeof(WCHAR);
    append_field( &out, &root );
    ctx->sizes.root = root.len * sizeof(WCHAR);
    append_field( &out, &exe );
    ctx->sizes.executable = exe.len * sizeof(WCHAR);
    if (entry.str) append_field( &out, &entry );
    ctx->sizes.entry_point = entry.len * sizeof(WCHAR);

    pos = text;
    while (wex_record_next_line( &pos, end, fields ) > 0)
    {
        if (!wex_record_is_keyword( &fields[0], "class" )) continue;
        append_field( &out, &fields[1] );
        *out++ = 0;
        append_field( &out, &fields[2] );
        *out++ = 0;
    }
    if (dep_count) memcpy( out, dep_classes, dep_count * sizeof(WCHAR) );
    out += dep_count;
    free( dep_classes );
    ctx->sizes.classes = classes;
    ctx->total = (char *)out - (char *)(ctx + 1);
    assert( ctx->total == ctx->sizes.full_name + ctx->sizes.family_name + ctx->sizes.app_id + ctx->sizes.root +
            ctx->sizes.executable + ctx->sizes.entry_point + ctx->sizes.classes );
    free( text );
    return ctx;

corrupt:
    free( text );
    set_error( STATUS_FILE_CORRUPT_ERROR );
    return NULL;

invalid:
    set_error( STATUS_INVALID_PARAMETER );
    return NULL;
}

struct uwp_context *uwp_context_retain( struct uwp_context *ctx )
{
    assert( ctx->refcount < INT_MAX );
    ctx->refcount++;
    return ctx;
}

void uwp_context_release( struct uwp_context *ctx )
{
    assert( ctx->refcount );
    if (!--ctx->refcount) free( ctx );
}

int uwp_context_is_executable( const struct uwp_context *ctx, struct fd *fd )
{
    struct stat st;
    int unix_fd;

    if (!fd || (unix_fd = get_unix_fd( fd )) == -1)
    {
        clear_error();
        return 0;
    }
    return !fstat( unix_fd, &st ) && S_ISREG( st.st_mode ) && st.st_dev == ctx->exe_dev && st.st_ino == ctx->exe_ino;
}

data_size_t uwp_context_get_data( const struct uwp_context *ctx, struct uwp_context_sizes *sizes, const void **data )
{
    *sizes = ctx->sizes;
    *data = ctx + 1;
    return ctx->total;
}
