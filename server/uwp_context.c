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
#include "thread.h"
#include "uwp_context.h"

#define CATALOG_DIR      "appx-catalog"     /* the records, in the prefix directory */
/* the records of the framework packages: the machine's catalog, on drive C: (the users' own cannot publish them) */
#define MACHINE_CATALOG_DIR "dosdevices/c:/ProgramData/WineExplorer/appx-catalog"
#define DRIVE_C_DIR      "dosdevices/c:"    /* the packages, anywhere on drive C: */
#define RECORD_SUFFIX    ".wexappx"
#define FULL_NAME_MAX    127   /* PACKAGE_FULL_NAME_MAX_LENGTH */
#define APP_ID_MAX       64
#define REL_PATH_MAX     512
#define ENTRY_POINT_MAX  256
#define APP_SERVICE_NAME_MAX 255
#define PARAMETER_GROUP_MAX  1024   /* "GroupId=Parameters" of a full-trust process */

static const char record_magic[] = "WEXAPPX 1";

struct uwp_context
{
    unsigned int             refcount;
    dev_t                    exe_dev;   /* the executable of the application */
    ino_t                    exe_ino;
    struct uwp_context_sizes sizes;
    data_size_t              total;     /* size of the strings that follow */
    /* WCHAR data[] */
};

struct field
{
    const WCHAR *str;
    size_t       len;   /* in characters */
};

static int is_name_char( WCHAR ch )
{
    return (ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
           ch == '.' || ch == '-';
}

static WCHAR to_lower( WCHAR ch )
{
    return (ch >= 'A' && ch <= 'Z') ? ch + 'a' - 'A' : ch;
}

/* compare a counted string with an ASCII string, ignoring ASCII case */
static int equal_ascii( const WCHAR *str, size_t len, const char *ascii, size_t ascii_len )
{
    size_t i;

    if (len != ascii_len) return 0;
    for (i = 0; i < len; i++) if (to_lower( str[i] ) != to_lower( (unsigned char)ascii[i] )) return 0;
    return 1;
}

static int equal_field( const struct field *a, const struct field *b )
{
    size_t i;

    if (a->len != b->len) return 0;
    for (i = 0; i < a->len; i++) if (to_lower( a->str[i] ) != to_lower( b->str[i] )) return 0;
    return 1;
}

/* is this field exactly the given keyword? */
static int is_keyword( const struct field *field, const char *keyword )
{
    size_t i, len = strlen( keyword );

    if (field->len != len) return 0;
    for (i = 0; i < len; i++) if (field->str[i] != (unsigned char)keyword[i]) return 0;
    return 1;
}

/* a line kind reserved for later additions ("x-" and a name): readers ignore it */
static int is_reserved_keyword( const struct field *field )
{
    return field->len > 2 && field->str[0] == 'x' && field->str[1] == '-';
}

/* a parameter group of a full-trust process: "GroupId=Parameters" with a group id that is not empty */
static int valid_parameter_group( const struct field *group )
{
    size_t i;

    if (group->len > PARAMETER_GROUP_MAX) return 0;
    for (i = 0; i < group->len; i++)
    {
        if (group->str[i] == '=') return i > 0;
        if (!is_name_char( group->str[i] )) return 0;
    }
    return 0;
}

/* a package full name is Name_Version_Architecture_ResourceId_PublisherId; return the length of the name
 * and the offset of the publisher id, or 0 when it is not one */
static int split_full_name( const char *name, size_t len, size_t *name_len, size_t *publisher )
{
    size_t i, count = 0, first = 0, last = 0;

    if (!len || len > FULL_NAME_MAX) return 0;
    for (i = 0; i < len; i++)
    {
        if (name[i] == '_')
        {
            if (!count++) first = i;
            last = i;
        }
        else if (!is_name_char( (unsigned char)name[i] )) return 0;
    }
    if (count != 4 || !first || last + 1 == len || name[0] == '.') return 0;
    *name_len = first;
    *publisher = last + 1;
    return 1;
}

/* a DOS device name (CON, PRN, AUX, NUL, COM1-9, LPT1-9, CONIN$, CONOUT$), with or without an extension: Windows
 * opens the device instead of a file of that name */
static int is_dos_device( const WCHAR *name, size_t len )
{
    static const char * const devices[] = { "con", "prn", "aux", "nul", "conin$", "conout$" };
    size_t i, base = 0;

    while (base < len && name[base] != '.') base++;
    while (base && name[base - 1] == ' ') base--;
    for (i = 0; i < ARRAY_SIZE(devices); i++)
        if (equal_ascii( name, base, devices[i], strlen( devices[i] ))) return 1;
    return base == 4 && name[3] >= '1' && name[3] <= '9' &&
           (equal_ascii( name, 3, "com", 3 ) || equal_ascii( name, 3, "lpt", 3 ));
}

/* a relative path inside the package: components separated by single backslashes, none of them "." or "..",
 * no drive, stream or device syntax */
static int valid_relative_path( const struct field *path )
{
    size_t i, start = 0;

    if (!path->len || path->len > REL_PATH_MAX) return 0;
    for (i = 0; i <= path->len; i++)
    {
        WCHAR ch = i < path->len ? path->str[i] : '\\';

        if (ch == '\\')
        {
            size_t n = i - start;

            if (!n) return 0;
            if (path->str[start] == '.' && (n == 1 || (n == 2 && path->str[start + 1] == '.'))) return 0;
            if (path->str[i - 1] == '.' || path->str[i - 1] == ' ') return 0;
            if (is_dos_device( path->str + start, n )) return 0;
            start = i + 1;
        }
        else if (ch < 0x20 || ch > 0x7e || ch == '/' || ch == ':' || ch == '"' || ch == '<' || ch == '>' ||
                 ch == '|' || ch == '?' || ch == '*')
            return 0;
    }
    return 1;
}

static int valid_class_id( const struct field *id )
{
    size_t i;

    if (!id->len || id->len > 255) return 0;
    for (i = 0; i < id->len; i++) if (!is_name_char( id->str[i] ) && id->str[i] != '_') return 0;
    return 1;
}

static int valid_app_id( const struct field *id )
{
    size_t i;

    if (!id->len || id->len > APP_ID_MAX) return 0;
    for (i = 0; i < id->len; i++) if (!is_name_char( id->str[i] ) || id->str[i] == '-') return 0;
    return 1;
}

/* split the next line of a record into its tab separated fields; returns the number of fields, 0 at the
 * end and -1 on a malformed line */
static int next_line( const WCHAR **pos, const WCHAR *end, struct field fields[4] )
{
    const WCHAR *p = *pos, *start = p;
    int count = 0;

    if (p == end) return 0;
    for (;; p++)
    {
        if (p == end) return -1;  /* the last line has no line feed */
        if (*p == '\t' || *p == '\n')
        {
            if (count == 4) return -1;
            fields[count].str = start;
            fields[count].len = p - start;
            count++;
            start = p + 1;
            if (*p == '\n') break;
        }
        else if (*p < 0x20 || *p > 0x7e) return -1;
    }
    *pos = p + 1;
    return count;
}

/* open a regular file below a directory of the prefix; a symbolic link in the last component is refused */
static int open_prefix_file( const char *dir, const char *name, struct stat *st )
{
    char path[sizeof(DRIVE_C_DIR) + FULL_NAME_MAX + 2 * REL_PATH_MAX + 16];
    int fd;

    if ((unsigned int)snprintf( path, sizeof(path), "%s/%s", dir, name ) >= sizeof(path)) return -1;
    if ((fd = openat( config_dir_fd, path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC )) == -1) return -1;
    if (fstat( fd, st ) || !S_ISREG( st->st_mode ))
    {
        close( fd );
        return -1;
    }
    return fd;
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
        set_error( STATUS_NOT_FOUND );
        return NULL;
    }
    if (st.st_size <= 0 || st.st_size > UWP_RECORD_MAX_BYTES || (st.st_size & 1))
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

/* find the one published package of a family; returns the length of its full name, 0 with the error set */
static size_t find_package( const char *catalog, const struct field *family, char full_name[FULL_NAME_MAX + 1] )
{
    const size_t suffix_len = sizeof(RECORD_SUFFIX) - 1;
    struct dirent *de;
    size_t found = 0;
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
            if (to_lower( family->str[i] ) != to_lower( (unsigned char)de->d_name[i] )) break;
        if (i < name_len || family->str[name_len] != '_') continue;
        if (!equal_ascii( family->str + name_len + 1, len - publisher, de->d_name + publisher, len - publisher ))
            continue;
        if (found)  /* two packages of the family: the main package is not known */
        {
            closedir( dir );
            set_error( STATUS_OBJECT_NAME_COLLISION );
            return 0;
        }
        memcpy( full_name, de->d_name, len );
        full_name[len] = 0;
        found = len;
    }
    closedir( dir );
    if (!found) set_error( STATUS_NOT_FOUND );
    return found;
}

static void append_ascii( WCHAR **pos, const char *str, size_t len )
{
    size_t i;

    for (i = 0; i < len; i++) *(*pos)++ = (unsigned char)str[i];
}

static void append_field( WCHAR **pos, const struct field *field )
{
    memcpy( *pos, field->str, field->len * sizeof(WCHAR) );
    *pos += field->len;
}

/* the package directory of a record: a path on drive C: whose last component is the package full name */
static int valid_root( const struct field *root, const char *full_name, size_t full_len, struct field *root_rel )
{
    if (root->len < 3 + full_len || to_lower( root->str[0] ) != 'c' || root->str[1] != ':' || root->str[2] != '\\')
        return 0;
    root_rel->str = root->str + 3;
    root_rel->len = root->len - 3;
    return valid_relative_path( root_rel ) &&
           !(root_rel->len > full_len && root_rel->str[root_rel->len - full_len - 1] != '\\') &&
           equal_ascii( root_rel->str + root_rel->len - full_len, full_len, full_name, full_len );
}

/* does the record hold a class line for this class? */
static int record_has_class( const WCHAR *text, size_t len, const struct field *id )
{
    const WCHAR *pos = text, *end = text + len;
    struct field fields[4];
    int ret;

    while ((ret = next_line( &pos, end, fields )) > 0)
        if (ret == 3 && is_keyword( &fields[0], "class" ) && equal_field( &fields[1], id )) return 1;
    return 0;
}

static size_t wide_len( const WCHAR *str )
{
    size_t len = 0;

    while (str[len]) len++;
    return len;
}

/* does a class table (class, NUL, path, NUL, ...) hold this class? */
static int table_has_class( const WCHAR *table, size_t count, const struct field *id )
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
    struct field fields[4], root, root_rel;
    int ret, framework = 0;
    size_t start = *used;

    if (next_line( &pos, end, fields ) != 1 ||
        !equal_ascii( fields[0].str, fields[0].len, record_magic, sizeof(record_magic) - 1 )) return 0;
    if (next_line( &pos, end, fields ) != 2 || !is_keyword( &fields[0], "root" )) return 0;
    root = fields[1];
    if (!valid_root( &root, full_name, full_len, &root_rel )) return 0;

    /* a record counts as a framework only by its own "framework 1" line; the classes of any other package stay out */
    for (scan = pos; (ret = next_line( &scan, end, fields )) > 0;)
        if (is_keyword( &fields[0], "framework" ) && ret == 2 && fields[1].len == 1 && fields[1].str[0] == '1') framework = 1;
    if (ret < 0 || !framework) return 0;

    while ((ret = next_line( &pos, end, fields )) > 0)
    {
        size_t need;

        if (!is_keyword( &fields[0], "class" )) continue;
        if (ret != 3 || !valid_class_id( &fields[1] ) || !valid_relative_path( &fields[2] )) goto fail;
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
 * (*count in characters), or NULL. A dependency that is missing or not usable is left out; the package then
 * starts without its classes. */
static WCHAR *dependency_classes( const WCHAR *text, size_t text_len, size_t own_bytes, size_t *count )
{
    const WCHAR *pos = text, *end = text + text_len;
    struct field fields[4];
    WCHAR *table = NULL;
    size_t used = 0, capacity = 0;
    int ret, deps = 0;

    *count = 0;
    next_line( &pos, end, fields );   /* the magic line and the root line were checked */
    next_line( &pos, end, fields );
    while ((ret = next_line( &pos, end, fields )) > 0)
    {
        char name[FULL_NAME_MAX + 1];
        size_t i, name_len, publisher, dep_len;
        WCHAR *dep_text;

        if (!is_keyword( &fields[0], "dependency" ) || ret != 2) continue;
        if (++deps > UWP_MAX_DEPENDENCIES) break;
        if (!fields[1].len || fields[1].len > FULL_NAME_MAX) continue;
        for (i = 0; i < fields[1].len; i++) name[i] = (char)fields[1].str[i];
        name[i] = 0;
        if (!split_full_name( name, fields[1].len, &name_len, &publisher )) continue;
        if (!(dep_text = read_record( MACHINE_CATALOG_DIR, name, &dep_len )))
        {
            clear_error();
            continue;
        }
        append_framework_classes( &table, &used, &capacity, UWP_CLASSES_MAX_BYTES - own_bytes, name, fields[1].len,
                                  text, text_len, dep_text, dep_len );
        free( dep_text );
    }
    if (!used)
    {
        free( table );
        return NULL;
    }
    *count = used;
    return table;
}

#define RECORD_APPS_MAX       100   /* the manifest schema's limit of applications in a package */
#define RECORD_SERVICES_MAX   256
#define RECORD_FULLTRUST_MAX  256

struct fulltrust_decl
{
    struct field app_id;
    struct field exe;
    struct field group;   /* the group id, empty for the default */
};

/* the declarations of a record must agree with each other (its lines are already checked one by one): unique
 * application ids and service names (ignoring case, as Windows does), app service and full-trust lines only for
 * declared applications, one executable per application's full-trust lines, one default group and unique group
 * ids per application */
static int valid_declarations( const WCHAR *text, size_t text_len )
{
    struct field apps[RECORD_APPS_MAX], services[RECORD_SERVICES_MAX], service_apps[RECORD_SERVICES_MAX], fields[4];
    struct fulltrust_decl fulltrust[RECORD_FULLTRUST_MAX];
    size_t app_count = 0, service_count = 0, fulltrust_count = 0, i, j;
    const WCHAR *pos = text, *end = text + text_len;
    int ret;

    next_line( &pos, end, fields );   /* the magic */
    next_line( &pos, end, fields );   /* the root */
    while ((ret = next_line( &pos, end, fields )) > 0)
    {
        if (is_keyword( &fields[0], "app" ))
        {
            if (app_count == RECORD_APPS_MAX) return 0;
            for (i = 0; i < app_count; i++) if (equal_field( &apps[i], &fields[1] )) return 0;
            apps[app_count++] = fields[1];
        }
        else if (is_keyword( &fields[0], "appservice" ))
        {
            if (service_count == RECORD_SERVICES_MAX) return 0;
            for (i = 0; i < service_count; i++) if (equal_field( &services[i], &fields[2] )) return 0;
            service_apps[service_count] = fields[1];
            services[service_count++] = fields[2];
        }
        else if (is_keyword( &fields[0], "fulltrust" ))
        {
            struct fulltrust_decl *decl;

            if (fulltrust_count == RECORD_FULLTRUST_MAX) return 0;
            decl = &fulltrust[fulltrust_count++];
            decl->app_id = fields[1];
            decl->exe = fields[2];
            decl->group.str = ret == 4 ? fields[3].str : NULL;
            decl->group.len = 0;
            if (ret == 4) while (fields[3].str[decl->group.len] != '=') decl->group.len++;
        }
    }

    for (i = 0; i < service_count; i++)
    {
        for (j = 0; j < app_count; j++) if (equal_field( &service_apps[i], &apps[j] )) break;
        if (j == app_count) return 0;
    }
    for (i = 0; i < fulltrust_count; i++)
    {
        for (j = 0; j < app_count; j++) if (equal_field( &fulltrust[i].app_id, &apps[j] )) break;
        if (j == app_count) return 0;
        for (j = 0; j < i; j++)
        {
            if (!equal_field( &fulltrust[i].app_id, &fulltrust[j].app_id )) continue;
            if (!equal_field( &fulltrust[i].exe, &fulltrust[j].exe )) return 0;
            if (equal_field( &fulltrust[i].group, &fulltrust[j].group )) return 0;   /* also two defaults */
        }
    }
    return 1;
}

struct uwp_context *uwp_context_from_aumid( const WCHAR *aumid, data_size_t len )
{
    char full_name[FULL_NAME_MAX + 1], exe_path[2 * REL_PATH_MAX + 2];
    const char *catalog;
    struct field family, app_id, fields[4], app = { NULL, 0 }, exe = { NULL, 0 }, entry = { NULL, 0 }, root, root_rel;
    const WCHAR *pos, *end;
    struct uwp_context *ctx = NULL;
    size_t i, count = len / sizeof(WCHAR), full_len, name_len, publisher, text_len, classes = 0, dep_count;
    WCHAR *text, *out, *dep_classes;
    struct stat st;
    int fd, ret;

    /* FamilyName!ApplicationId */
    if (!count || (len & 1) || count > FULL_NAME_MAX + 1 + APP_ID_MAX) goto invalid;
    for (i = 0; i < count; i++) if (aumid[i] == '!') break;
    if (i == count) goto invalid;
    family.str = aumid;
    family.len = i;
    app_id.str = aumid + i + 1;
    app_id.len = count - i - 1;
    if (!family.len || !valid_app_id( &app_id )) goto invalid;
    for (i = 0; i < family.len; i++) if (!is_name_char( family.str[i] ) && family.str[i] != '_') goto invalid;

    /* the user's own packages first, then those installed for every user (the machine catalog, which only an
     * administrator writes; the files of such a package are in C:\Program Files\WindowsApps) */
    catalog = CATALOG_DIR;
    if (!(full_len = find_package( catalog, &family, full_name )))
    {
        if (get_error() != STATUS_NOT_FOUND) return NULL;
        catalog = MACHINE_CATALOG_DIR;
        if (!(full_len = find_package( catalog, &family, full_name ))) return NULL;
        set_error( STATUS_SUCCESS );   /* the user's catalog had none: that error is not the answer */
    }
    if (!split_full_name( full_name, full_len, &name_len, &publisher )) goto invalid;
    if (!(text = read_record( catalog, full_name, &text_len ))) return NULL;

    /* A record that cannot be read completely is an error: it never counts as "no package". */
    pos = text;
    end = text + text_len;
    if (next_line( &pos, end, fields ) != 1 ||
        !equal_ascii( fields[0].str, fields[0].len, record_magic, sizeof(record_magic) - 1 ))
        goto corrupt;

    /* the package directory: a path on drive C: whose last component is the package full name */
    if (next_line( &pos, end, fields ) != 2 || !is_keyword( &fields[0], "root" )) goto corrupt;
    root = fields[1];
    if (!valid_root( &root, full_name, full_len, &root_rel )) goto corrupt;

    while ((ret = next_line( &pos, end, fields )))
    {
        /* the publisher and the dependencies are information for the package APIs of kernelbase */
        if (is_keyword( &fields[0], "publisher" ) || is_keyword( &fields[0], "dependency" ) ||
            is_keyword( &fields[0], "framework" ))
        {
            if (ret != 2 || !fields[1].len) goto corrupt;
            continue;
        }
        /* an app service an application declares: information for the app-service broker */
        if (is_keyword( &fields[0], "appservice" ))
        {
            if (ret < 3 || !valid_app_id( &fields[1] ) || !fields[2].len || fields[2].len > APP_SERVICE_NAME_MAX)
                goto corrupt;
            if (ret == 4 && (!fields[3].len || fields[3].len > ENTRY_POINT_MAX)) goto corrupt;
            continue;
        }
        if (ret > 0 && is_reserved_keyword( &fields[0] )) continue;
        if (ret < 3 || !valid_relative_path( &fields[2] )) goto corrupt;
        /* a full-trust process of an application: information for FullTrustProcessLauncher */
        if (is_keyword( &fields[0], "fulltrust" ))
        {
            if (!valid_app_id( &fields[1] )) goto corrupt;
            if (ret == 4 && !valid_parameter_group( &fields[3] )) goto corrupt;
            continue;
        }
        if (is_keyword( &fields[0], "app" ))
        {
            if (!valid_app_id( &fields[1] )) goto corrupt;
            if (ret == 4 && (!fields[3].len || fields[3].len > ENTRY_POINT_MAX)) goto corrupt;
            if (!equal_field( &fields[1], &app_id )) continue;
            if (app.str) goto corrupt;  /* declared twice */
            app = fields[1];
            exe = fields[2];
            if (ret == 4) entry = fields[3];
        }
        else if (is_keyword( &fields[0], "class" ))
        {
            if (ret != 3 || !valid_class_id( &fields[1] )) goto corrupt;
            classes += (fields[1].len + fields[2].len + 2) * sizeof(WCHAR);
        }
        else goto corrupt;
    }
    if (!valid_declarations( text, text_len )) goto corrupt;
    if (!app.str)
    {
        free( text );
        set_error( STATUS_NOT_FOUND );
        return NULL;
    }

    /* the executable the application has to be started from */
    for (i = 0; i < root_rel.len; i++) exe_path[i] = root_rel.str[i] == '\\' ? '/' : (char)root_rel.str[i];
    exe_path[i] = '/';
    ret = i + 1;
    for (i = 0; i < exe.len; i++) exe_path[ret + i] = exe.str[i] == '\\' ? '/' : (char)exe.str[i];
    exe_path[ret + i] = 0;
    if ((fd = open_prefix_file( DRIVE_C_DIR, exe_path, &st )) == -1)
    {
        free( text );
        set_error( STATUS_OBJECT_NAME_NOT_FOUND );
        return NULL;
    }
    close( fd );

    /* the classes of the package's dependencies follow its own */
    dep_classes = dependency_classes( text, text_len, classes, &dep_count );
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
    while (next_line( &pos, end, fields ) > 0)
    {
        if (!is_keyword( &fields[0], "class" )) continue;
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
