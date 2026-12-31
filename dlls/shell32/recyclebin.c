/*
 * Trash virtual folder support
 *
 * Copyright (C) 2006 Mikolaj Zalewski
 * Copyright 2011 Jay Yang
 * Copyright 2021 Alexandre Julliard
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

#define COBJMACROS

#include <stdarg.h>

#include "winerror.h"
#include "windef.h"
#include "winbase.h"
#include "winternl.h"
#include "winreg.h"
#include "winuser.h"
#include "shlwapi.h"
#include "ntquery.h"
#include "shlobj.h"
#include "shresdef.h"
#include "shellfolder.h"
#include "shellapi.h"
#include "knownfolders.h"
#include "wine/debug.h"

#include "shell32_main.h"
#include "pidl.h"
#include "shfldr.h"

WINE_DEFAULT_DEBUG_CHANNEL(recyclebin);

static const shvheader RecycleBinColumns[] =
{
    {&FMTID_Storage,   PID_STG_NAME,       IDS_SHV_COLUMN1,        SHCOLSTATE_TYPE_STR|SHCOLSTATE_ONBYDEFAULT,  LVCFMT_LEFT,  30},
    {&FMTID_Displaced, PID_DISPLACED_FROM, IDS_SHV_COLUMN_DELFROM, SHCOLSTATE_TYPE_STR|SHCOLSTATE_ONBYDEFAULT,  LVCFMT_LEFT,  30},
    {&FMTID_Displaced, PID_DISPLACED_DATE, IDS_SHV_COLUMN_DELDATE, SHCOLSTATE_TYPE_DATE|SHCOLSTATE_ONBYDEFAULT, LVCFMT_LEFT,  20},
    {&FMTID_Storage,   PID_STG_SIZE,       IDS_SHV_COLUMN2,        SHCOLSTATE_TYPE_INT|SHCOLSTATE_ONBYDEFAULT,  LVCFMT_RIGHT, 20},
    {&FMTID_Storage,   PID_STG_STORAGETYPE,IDS_SHV_COLUMN3,        SHCOLSTATE_TYPE_INT|SHCOLSTATE_ONBYDEFAULT,  LVCFMT_LEFT,  20},
    {&FMTID_Storage,   PID_STG_WRITETIME,  IDS_SHV_COLUMN4,        SHCOLSTATE_TYPE_DATE|SHCOLSTATE_ONBYDEFAULT, LVCFMT_LEFT,  20},
/*    {&FMTID_Storage,   PID_STG_CREATETIME, "creation time",  SHCOLSTATE_TYPE_DATE,                        LVCFMT_LEFT,  20}, */
/*    {&FMTID_Storage,   PID_STG_ATTRIBUTES, "attribs",        SHCOLSTATE_TYPE_STR,                         LVCFMT_LEFT,  20},       */
};

#define COLUMN_NAME    0
#define COLUMN_DELFROM 1
#define COLUMN_DATEDEL 2
#define COLUMN_SIZE    3
#define COLUMN_TYPE    4
#define COLUMN_MTIME   5

#define COLUMNS_COUNT  6

static const WIN32_FIND_DATAW *get_trash_item_data( LPCITEMIDLIST id )
{
    if (id->mkid.cb < 2 + 1 + sizeof(WIN32_FIND_DATAW) + 2) return NULL;
    if (id->mkid.abID[0] != 0) return NULL;
    return (const WIN32_FIND_DATAW *)(id->mkid.abID + 1);
}

static INIT_ONCE trash_dir_once;
static WCHAR *trash_dir;
static WCHAR *trash_info_dir;
static ULONG random_seed;

extern void CDECL wine_get_host_version( const char **sysname, const char **release );

static BOOL is_macos(void)
{
    const char *sysname;

    wine_get_host_version( &sysname, NULL );
    return !strcmp( sysname, "Darwin" );
}

static BOOL WINAPI init_trash_dirs( INIT_ONCE *once, void *param, void **context )
{
    const WCHAR *home = _wgetenv( L"WINEHOMEDIR" );
    WCHAR *info = NULL, *files = NULL;
    ULONG len;

    if (!home) return TRUE;
    if (is_macos())
    {
        files = malloc( (wcslen(home) + ARRAY_SIZE(L"\\.Trash")) * sizeof(WCHAR) );
        lstrcpyW( files, home );
        lstrcatW( files, L"\\.Trash" );
        files[1] = '\\';  /* change \??\ to \\?\ */
    }
    else
    {
        const WCHAR *data_home = _wgetenv( L"WINE_HOST_XDG_DATA_HOME" );
        const WCHAR *fmt = L"%s/.local/share/Trash";
        WCHAR *p;

        if (data_home && data_home[0] == '/')
        {
            home = data_home;
            fmt = L"\\??\\unix%s/Trash";
        }
        len = lstrlenW(home) + lstrlenW(fmt) + 7;
        files = malloc( len * sizeof(WCHAR) );
        swprintf( files, len, fmt, home );
        files[1] = '\\';  /* change \??\ to \\?\ */
        for (p = files; *p; p++) if (*p == '/') *p = '\\';
        SHCreateDirectoryExW( NULL, files, NULL );
        info = malloc( len * sizeof(WCHAR) );
        lstrcpyW( info, files );
        lstrcatW( files, L"\\files" );
        lstrcatW( info, L"\\info" );
        if (!CreateDirectoryW( info, NULL ) && GetLastError() != ERROR_ALREADY_EXISTS) goto done;
        trash_info_dir = info;
    }

    if (!CreateDirectoryW( files, NULL ) && GetLastError() != ERROR_ALREADY_EXISTS) goto done;
    trash_dir = files;
    random_seed = GetTickCount();
    return TRUE;

done:
    free( files );
    free( info );
    return TRUE;
}

/* ---- the bins of other file systems: the freedesktop.org Trash specification 1.0
 *
 * A file goes into the bin of the file system that it is on, .Trash-UID at its mount point: nothing is copied, and folders can go there
 * too. Linux' file managers show the same bins.
 * ponytail: not .Trash/UID, which an administrator may have made: its sticky bit would have to be checked, which cannot be seen here. */

struct trash_bin
{
    WCHAR files[MAX_PATH], info[MAX_PATH];
    char top[MAX_PATH];   /* the mount point, "" for the bin in the home folder */
};

static char *read_unix_file( const WCHAR *name )
{
    DWORD size = 0, read, max = 0;
    char *data = NULL, *new;
    HANDLE file = CreateFileW( name, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL );

    if (file == INVALID_HANDLE_VALUE) return NULL;
    do
    {
        if (size == max)
        {
            if (!(new = realloc( data, max + 4097 ))) break;
            data = new;
            max += 4096;
        }
        if (!ReadFile( file, data + size, max - size, &read, NULL )) read = 0;
        size += read;
    } while (read);
    CloseHandle( file );
    if (data) data[size] = 0;
    return data;
}

enum mount_kind
{
    MOUNT_OTHER,        /* the network, or something of the system */
    MOUNT_DISK,
    MOUNT_NO_OWNERS,    /* a disk with a file system of Windows: whoever may use it may read everything on it */
};

/* The next mount point of a list as /proc/self/mounts has it; FALSE at its end. */
static BOOL next_mount( char **pos, char **top, enum mount_kind *kind )
{
    char *line, *end, *src, *dst;

    while ((line = *pos) && *line)
    {
        if ((end = strchr( line, '\n' ))) *end++ = 0;
        *pos = end;
        *kind = strncmp( line, "/dev/", 5 ) ? MOUNT_OTHER : MOUNT_DISK;
        if (!(src = strchr( line, ' ' ))) continue;
        *top = dst = ++src;
        while (*src && *src != ' ')
        {
            if (src[0] == '\\' && src[1] >= '0' && src[1] <= '3' && src[2] && src[3])
            {
                *dst++ = ((src[1] - '0') << 6) | ((src[2] - '0') << 3) | (src[3] - '0');
                src += 4;
            }
            else *dst++ = *src++;
        }
        if (*kind == MOUNT_DISK && (!strncmp( src, " vfat ", 6 ) || !strncmp( src, " exfat ", 7 ) || !strncmp( src, " ntfs3 ", 7 ) || !strncmp( src, " fuseblk ", 9 )))
            *kind = MOUNT_NO_OWNERS;
        *dst = 0;
        return TRUE;
    }
    return FALSE;
}

/* the mount point of the file system that a file is on */
static BOOL get_mount_point( const char *name, char top[MAX_PATH], enum mount_kind *kind )
{
    char *mounts = read_unix_file( L"\\\\?\\unix\\proc\\self\\mounts" ), *pos = mounts, *dir;
    size_t len, best = 0;
    enum mount_kind this_kind;

    while (next_mount( &pos, &dir, &this_kind ))
    {
        len = strlen( dir );
        if (len == 1) len = 0;   /* the root */
        if (len >= MAX_PATH - 1 || len + 1 < best || strncmp( name, dir, len ) || (name[len] && name[len] != '/')) continue;
        best = len + 1;
        strcpy( top, dir );
        *kind = this_kind;
    }
    free( mounts );
    return best;
}

static BOOL unix_to_nt_name( const char *name, WCHAR *out, UINT size )
{
    static const WCHAR prefix[] = L"\\\\?\\unix";
    WCHAR *p;

    wcscpy( out, prefix );
    if (!MultiByteToWideChar( CP_UNIXCP, 0, name, -1, out + wcslen( prefix ), size - wcslen( prefix ))) return FALSE;
    for (p = out + wcslen( prefix ); *p; p++) if (*p == '/') *p = '\\';
    return TRUE;
}

static BOOL is_own_folder( const WCHAR *dir, enum mount_kind kind )
{
    static const TOKEN_INFORMATION_CLASS classes[] = { TokenUser, TokenOwner };
    BYTE buffer[sizeof(SECURITY_DESCRIPTOR) + 5 * SECURITY_MAX_SID_SIZE], sid[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    DWORD attr = GetFileAttributesW( dir ), size, i;
    BOOL defaulted;
    PSID owner;

    if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY) || (attr & FILE_ATTRIBUTE_REPARSE_POINT)) return FALSE;
    if (kind == MOUNT_NO_OWNERS) return TRUE;
    if (!GetFileSecurityW( dir, OWNER_SECURITY_INFORMATION, buffer, sizeof(buffer), &size ) ||
        !GetSecurityDescriptorOwner( buffer, &owner, &defaulted ) || !owner) return FALSE;
    for (i = 0; i < ARRAY_SIZE(classes); i++)   /* either begins with a pointer to the SID */
        if (GetTokenInformation( GetCurrentProcessToken(), classes[i], sid, sizeof(sid), &size ) && EqualSid( *(PSID *)sid, owner )) return TRUE;
    return FALSE;
}

/* the bin of the file system with this mount point; create: for a file that is to go there */
static BOOL get_volume_bin( const char *top, enum mount_kind kind, BOOL create, struct trash_bin *bin )
{
    static unsigned int uid = ~0u;
    SECURITY_ATTRIBUTES sa = { sizeof(sa) };
    WCHAR dir[MAX_PATH];
    char name[MAX_PATH + 20], *status, *p;
    BOOL ret;

    if (uid == ~0u)
    {
        /* the server opens the files, so this is its user, as it has to be */
        if ((status = read_unix_file( L"\\\\?\\unix\\proc\\self\\status" )) && (p = strstr( status, "\nUid:" ))) uid = strtoul( p + 5, NULL, 10 );
        free( status );
        if (uid == ~0u) return FALSE;
    }
    snprintf( name, sizeof(name), "%s/.Trash-%u", strcmp( top, "/" ) ? top : "", uid );
    if (!unix_to_nt_name( name, dir, ARRAY_SIZE(dir) - 7 )) return FALSE;
    if (create && GetFileAttributesW( dir ) == INVALID_FILE_ATTRIBUTES)
    {
        if (!(sa.lpSecurityDescriptor = get_private_descriptor())) return FALSE;
        ret = CreateDirectoryW( dir, &sa );
        LocalFree( sa.lpSecurityDescriptor );
        if (!ret) return FALSE;
    }
    swprintf( bin->files, ARRAY_SIZE(bin->files), L"%s\\files", dir );
    swprintf( bin->info, ARRAY_SIZE(bin->info), L"%s\\info", dir );
    strcpy( bin->top, top );
    /* somebody else could have made it, to see what is thrown away, or to have something put back */
    if (!is_own_folder( dir, kind )) return FALSE;
    if (create)
    {
        CreateDirectoryW( bin->files, NULL );
        CreateDirectoryW( bin->info, NULL );
    }
    return is_own_folder( bin->files, kind ) && is_own_folder( bin->info, kind );
}

static BOOL get_home_bin( struct trash_bin *bin )
{
    InitOnceExecuteOnce( &trash_dir_once, init_trash_dirs, NULL, NULL );
    if (!trash_dir) return FALSE;
    lstrcpynW( bin->files, trash_dir, ARRAY_SIZE(bin->files) );
    lstrcpynW( bin->info, trash_info_dir ? trash_info_dir : L"", ARRAY_SIZE(bin->info) );
    bin->top[0] = 0;
    return TRUE;
}

/* The bin for a file. As on Windows there is none for sticks, discs and the network: what is deleted there is gone.
 * home_too: the one in the home folder will do, where the user may not make one: a file is copied there */
static BOOL get_file_bin( const WCHAR *path, BOOL create, BOOL home_too, struct trash_bin *bin )
{
    char *name, *home, top[MAX_PATH], home_top[MAX_PATH];
    WCHAR root[] = { path[0], ':', '\\', 0 };
    enum mount_kind kind, home_kind;
    BOOL other;

    if (path[0] && path[1] == ':')
    {
        UINT type = GetDriveTypeW( root );
        if (type != DRIVE_FIXED && type != DRIVE_RAMDISK) return FALSE;
    }
    else if (PathIsUNCW( path )) return FALSE;
    if (!get_home_bin( bin )) return FALSE;
    if (is_macos() || !(name = get_real_unix_name( path ))) return TRUE;
    if (!(home = wine_get_unix_file_name( bin->files )))
    {
        HeapFree( GetProcessHeap(), 0, name );
        return TRUE;
    }
    other = get_mount_point( name, top, &kind ) && get_mount_point( home, home_top, &home_kind ) && kind && strcmp( top, home_top );
    HeapFree( GetProcessHeap(), 0, name );
    HeapFree( GetProcessHeap(), 0, home );
    return !other || get_volume_bin( top, kind, create, bin ) || (home_too && get_home_bin( bin ));
}

BOOL is_trash_available( const WCHAR *path )
{
    struct trash_bin bin;

    return get_file_bin( path, FALSE, TRUE, &bin );
}

static void encode( const char *src, char *dst )
{
    static const char escape_chars[] = "^&`{}|[]'<>\\#%\"+";
    static const char hexchars[] = "0123456789ABCDEF";

    for ( ; *src; src++)
    {
        if (*src <= 0x20 || *src >= 0x7f || strchr( escape_chars, *src ))
        {
            *dst++ = '%';
            *dst++ = hexchars[(unsigned char)*src / 16];
            *dst++ = hexchars[(unsigned char)*src % 16];
        }
        else *dst++ = *src;
    }
    *dst = 0;
}

static char *decode( char *buf )
{
    const char *src = buf;
    char *dst = buf;  /* decode in place */

    while (*src)
    {
        if (*src == '%')
        {
            unsigned char v;

            if (src[1] >= '0' && src[1] <= '9') v = src[1] - '0';
            else if (src[1] >= 'A' && src[1] <= 'F') v = src[1] - 'A' + 10;
            else if (src[1] >= 'a' && src[1] <= 'f') v = src[1] - 'a' + 10;
            else goto next;
            v <<= 4;
            if (src[2] >= '0' && src[2] <= '9') v += src[2] - '0';
            else if (src[2] >= 'A' && src[2] <= 'F') v += src[2] - 'A' + 10;
            else if (src[2] >= 'a' && src[2] <= 'f') v += src[2] - 'a' + 10;
            else goto next;
            *dst++ = v;
        next:
            if (src[1] && src[2]) src += 3;
            else break;
        }
        else *dst++ = *src++;
    }
    *dst = 0;
    return buf;
}

static BOOL write_trashinfo_file( HANDLE handle, const WCHAR *orig_path, const struct trash_bin *bin )
{
    char *path, *name, *buffer;
    SYSTEMTIME now;
    DWORD written;
    BOOL ret;

    if (!(path = name = get_real_unix_name( orig_path ))) return FALSE;
    if (bin->top[0])   /* the disk may be somewhere else the next time */
    {
        size_t len = strcmp( bin->top, "/" ) ? strlen( bin->top ) : 0;

        if (strncmp( name, bin->top, len ) || name[len] != '/' || !name[len + 1])
        {
            HeapFree( GetProcessHeap(), 0, path );
            return FALSE;
        }
        name += len + 1;
    }
    GetLocalTime( &now );

    buffer = malloc( strlen(path) * 3 + 128 );
    strcpy( buffer, "[Trash Info]\nPath=" );
    encode( name, buffer + strlen(buffer) );
    sprintf( buffer + strlen(buffer), "\nDeletionDate=%04u-%02u-%02uT%02u:%02u:%02u\n",
             now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond);
    /* without it nobody would find the file in the bin: the disk may be full */
    ret = WriteFile( handle, buffer, strlen(buffer), &written, NULL ) && written == strlen(buffer);
    HeapFree( GetProcessHeap(), 0, path );
    free( buffer );
    return ret;
}

static void read_trashinfo_file( HANDLE handle, const struct trash_bin *bin, WIN32_FIND_DATAW *data )
{
    ULONG size;
    WCHAR *path;
    char *buffer, *next, *p, *full;
    int header = 0;

    size = GetFileSize( handle, NULL );
    if (!(buffer = malloc( size + 1 ))) return;
    if (!ReadFile( handle, buffer, size, &size, NULL )) size = 0;
    buffer[size] = 0;
    next = buffer;
    while (next)
    {
        p = next;
        if ((next = strchr( next, '\n' ))) *next++ = 0;
        while (*p == ' ' || *p == '\t') p++;
        if (!strncmp( p, "[Trash Info]", 12 ))
        {
            header++;
            continue;
        }
        if (header && !strncmp( p, "Path=", 5 ))
        {
            p = decode( p + 5 );
            full = NULL;
            /* a disk may come from anywhere, and says only where on itself a file was */
            if (bin->top[0] && *p != '/' && (full = malloc( strlen( bin->top ) + strlen( p ) + 3 )))
            {
                sprintf( full, "%s/%s/", strcmp( bin->top, "/" ) ? bin->top : "", p );
                if (strstr( full, "/../" )) full[0] = 0;
                else full[strlen( full ) - 1] = 0;
            }
            if (bin->top[0]) path = full && full[0] ? wine_get_dos_file_name( full ) : NULL;
            else path = *p == '/' ? wine_get_dos_file_name( p ) : NULL;
            free( full );
            if (path)
            {
                lstrcpynW( data->cFileName, path, MAX_PATH );
                HeapFree( GetProcessHeap(), 0, path );
            }
            else
            {
                /* show only the file name */
                char *file = strrchr( p, '/' );
                if (!file) file = p;
                else file++;
                MultiByteToWideChar( CP_UNIXCP, 0, file, -1, data->cFileName, MAX_PATH );
            }
            continue;
        }
        if (header && !strncmp( p, "DeletionDate=", 13 ))
        {
            int year, mon, day, hour, min, sec;
            if (sscanf( p + 13, "%d-%d-%dT%d:%d:%d", &year, &mon, &day, &hour, &min, &sec ) == 6)
            {
                SYSTEMTIME time = { year, mon, 0, day, hour, min, sec };
                FILETIME ft;
                if (SystemTimeToFileTime( &time, &ft ))
                    LocalFileTimeToFileTime( &ft, &data->ftLastAccessTime );
            }
        }
    }
    free( buffer );
}


/* the name of a file of a bin with a drive letter */
static BOOL get_dos_name( const WCHAR *nt_name, WCHAR out[MAX_PATH] )
{
    char *unix_name = wine_get_unix_file_name( nt_name );
    WCHAR *name = unix_name ? wine_get_dos_file_name( unix_name ) : NULL;
    BOOL ret = name && wcslen( name ) < MAX_PATH;

    if (ret) wcscpy( out, name );
    HeapFree( GetProcessHeap(), 0, unix_name );
    HeapFree( GetProcessHeap(), 0, name );
    return ret;
}

/* The name of a file in the bin. The bytes that ".trashinfo" and a number take must fit after it (NAME_MAX); the real name is in the
 * information file, so a shorter one does. */
static int get_bin_name_len( const WCHAR *file )
{
    int len = lstrlenW( file );

    if (WideCharToMultiByte( CP_UTF8, 0, file, len, NULL, 0, NULL, NULL ) <= 255 - 10 - 9) return len;
    while (len && WideCharToMultiByte( CP_UTF8, 0, file, len, NULL, 0, NULL, NULL ) > 200) len--;
    if (len && IS_HIGH_SURROGATE( file[len - 1] )) len--;
    while (len && (file[len - 1] == ' ' || file[len - 1] == '.')) len--;
    return len;
}

BOOL trash_file( const WCHAR *path )
{
    WCHAR *dest = NULL, *file = PathFindFileNameW( path );
    int namelen = get_bin_name_len( file );
    BOOL ret = TRUE;
    ULONG i, len;
    struct trash_bin bin;
    WCHAR full[MAX_PATH], inside[MAX_PATH];

    len = GetFullPathNameW( path, ARRAY_SIZE(full), full, NULL );
    if (!len || len >= ARRAY_SIZE(full) || !get_file_bin( full, TRUE, TRUE, &bin )) return FALSE;
    /* what is in the bin already is deleted for good */
    if (get_dos_name( bin.files, inside ) && PathIsPrefixW( inside, full )) return FALSE;

    len = lstrlenW(bin.files) + lstrlenW(file) + 11;
    dest = malloc( len * sizeof(WCHAR) );

    if (bin.info[0])
    {
        HANDLE handle;
        ULONG infolen = lstrlenW(bin.info) + lstrlenW(file) + 21;
        WCHAR *info = malloc( infolen * sizeof(WCHAR) );

        swprintf( info, infolen, L"%s\\%.*s.trashinfo", bin.info, namelen, file );
        for (i = 0; i < 1000; i++)
        {
            handle = CreateFileW( info, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, 0 );
            if (handle != INVALID_HANDLE_VALUE) break;
            swprintf( info, infolen, L"%s\\%.*s-%08x.trashinfo", bin.info, namelen, file, RtlRandom( &random_seed ));
        }
        if (handle == INVALID_HANDLE_VALUE) ret = FALSE;
        else
        {
            if ((ret = write_trashinfo_file( handle, full, &bin )))
            {
                int pathlen = lstrlenW(info) - lstrlenW(bin.info) - 10 /* .trashinfo */;
                DWORD attr = GetFileAttributesW( path );

                swprintf( dest, len, L"%s%.*s", bin.files, pathlen, info + lstrlenW(bin.info) );
                /* on a file system of its own nothing is copied; from another one a file that is marked as read-only could not be removed */
                if (!bin.top[0] && (attr & FILE_ATTRIBUTE_READONLY)) SetFileAttributesW( path, attr & ~FILE_ATTRIBUTE_READONLY );
                ret = MoveFileExW( path, dest, bin.top[0] ? 0 : MOVEFILE_COPY_ALLOWED );
                if (!bin.top[0] && (attr & FILE_ATTRIBUTE_READONLY)) SetFileAttributesW( ret ? dest : path, attr );
            }
            CloseHandle( handle );
            if (!ret) DeleteFileW( info );
        }
        free( info );
    }
    else
    {
        swprintf( dest, len, L"%s\\%s", bin.files, file );
        for (i = 0; i < 1000; i++)
        {
            ret = MoveFileW( path, dest );
            if (ret || GetLastError() != ERROR_ALREADY_EXISTS) break;
            swprintf( dest, len, L"%s\\%s-%08x", bin.files, file, RtlRandom( &random_seed ));
        }
    }
    if (ret) TRACE( "%s -> %s\n", debugstr_w(path), debugstr_w(dest) );
    free( dest );
    return ret;
}

/* the file with the information about a file of a bin, if there are such */
static WCHAR *get_info_name( const WCHAR *file )
{
    const WCHAR *name = PathFindFileNameW( file );
    WCHAR *info;
    ULONG len = lstrlenW(file) + 12, dir = name - file - 6;   /* "files\" */

    if (!trash_info_dir || !(info = malloc( len * sizeof(WCHAR) ))) return NULL;
    swprintf( info, len, L"%.*sinfo\\%s.trashinfo", (int)dir, file, name );
    return info;
}

static BOOL get_trash_item_info( const WCHAR *file, const struct trash_bin *bin, WIN32_FIND_DATAW *data )
{
    WCHAR *info;
    HANDLE handle;

    if (!bin->info[0]) return !!wcscmp( data->cFileName, L".DS_Store" );
    if (!(info = get_info_name( file ))) return FALSE;
    handle = CreateFileW( info, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, 0 );
    free( info );
    if (handle == INVALID_HANDLE_VALUE) return FALSE;
    read_trashinfo_file( handle, bin, data );
    CloseHandle( handle );
    return TRUE;
}

static HRESULT add_trash_item( const struct trash_bin *bin, WIN32_FIND_DATAW *orig_data, LPITEMIDLIST **pidls,
                               ULONG *count, ULONG *size )
{
    ITEMIDLIST *pidl;
    WIN32_FIND_DATAW *data;
    WCHAR filename[2 * MAX_PATH];
    ULONG len;

    swprintf( filename, ARRAY_SIZE(filename), L"%s\\%s", bin->files, orig_data->cFileName );
    len = offsetof( ITEMIDLIST, mkid.abID[1 + sizeof(*data) + (lstrlenW(filename)+1) * sizeof(WCHAR)]);
    if (!(pidl = SHAlloc( len + 2 ))) return E_OUTOFMEMORY;
    pidl->mkid.cb = len;
    pidl->mkid.abID[0] = 0;
    data = (WIN32_FIND_DATAW *)(pidl->mkid.abID + 1);
    memcpy( data, orig_data, sizeof(*data) );
    lstrcpyW( (WCHAR *)(data + 1), filename );
    *(USHORT *)((char *)pidl + len) = 0;

    if (get_trash_item_info( filename, bin, data ))
    {
        if (*count == *size)
        {
            LPITEMIDLIST *new;

            *size = max( *size * 2, 32 );
            new = realloc( *pidls, *size * sizeof(**pidls) );
            if (!new)
            {
                SHFree( pidl );
                return E_OUTOFMEMORY;
            }
            *pidls = new;
        }
        (*pidls)[(*count)++] = pidl;
    }
    else SHFree( pidl );  /* ignore it */
    return S_OK;
}

static HRESULT enum_bin( const struct trash_bin *bin, LPITEMIDLIST **pidls, ULONG *count, ULONG *size )
{
    WCHAR pattern[MAX_PATH + 2];
    WIN32_FIND_DATAW data;
    HRESULT hr = S_OK;
    HANDLE handle;

    swprintf( pattern, ARRAY_SIZE(pattern), L"%s\\*", bin->files );
    if ((handle = FindFirstFileW( pattern, &data )) == INVALID_HANDLE_VALUE) return S_OK;
    do
    {
        if (!wcscmp( data.cFileName, L"." )) continue;
        if (!wcscmp( data.cFileName, L".." )) continue;
        hr = add_trash_item( bin, &data, pidls, count, size );
    } while (hr == S_OK && FindNextFileW( handle, &data ));
    FindClose( handle );
    return hr;
}

/* root: only the bin of this drive; NULL or "" for all of them, those that Linux programs have made on a stick too */
static HRESULT enum_trash_items( const WCHAR *root, LPITEMIDLIST **pidls, int *ret_count )
{
    char *mounts, *pos, *top, *home, home_top[MAX_PATH];
    LPITEMIDLIST *ret = NULL;
    ULONG count = 0, size = 0;
    struct trash_bin bin;
    HRESULT hr = S_OK;
    enum mount_kind kind;

    *pidls = NULL;
    *ret_count = 0;
    if (root && root[0])
    {
        if (get_file_bin( root, FALSE, FALSE, &bin )) hr = enum_bin( &bin, &ret, &count, &size );
    }
    else
    {
        if (!get_home_bin( &bin )) return E_FAIL;
        home = wine_get_unix_file_name( bin.files );
        hr = enum_bin( &bin, &ret, &count, &size );
        if (!is_macos() && home && get_mount_point( home, home_top, &kind ))
        {
            pos = mounts = read_unix_file( L"\\\\?\\unix\\proc\\self\\mounts" );
            while (hr == S_OK && next_mount( &pos, &top, &kind ))
                if (kind && strlen( top ) < MAX_PATH - 1 && strcmp( top, home_top ) && get_volume_bin( top, kind, FALSE, &bin ))
                    hr = enum_bin( &bin, &ret, &count, &size );
            free( mounts );
        }
        HeapFree( GetProcessHeap(), 0, home );
    }

    if (FAILED(hr)) while (count) SHFree( ret[--count] );
    else if (count)
    {
        *pidls = SHAlloc( count * sizeof(**pidls) );
        memcpy( *pidls, ret, count * sizeof(**pidls) );
    }
    free( ret );
    *ret_count = count;
    return hr;
}

static void remove_trashinfo( const WCHAR *file )
{
    WCHAR *info = get_info_name( file );

    if (info) DeleteFileW( info );
    free( info );
}

static HRESULT restore_trash_item( LPCITEMIDLIST pidl )
{
    const WIN32_FIND_DATAW *data = get_trash_item_data( pidl );
    const WCHAR *from = (const WCHAR *)(data + 1);
    WCHAR dir[MAX_PATH];

    if (!wcschr( data->cFileName, '\\' ))
    {
        FIXME( "original name for %s not available\n", debugstr_w(data->cFileName) );
        return E_NOTIMPL;
    }
    lstrcpynW( dir, data->cFileName, ARRAY_SIZE(dir) );
    PathRemoveFileSpecW( dir );
    SHCreateDirectoryExW( NULL, dir, NULL );   /* its folder may be gone too */
    /* never from the bin of a disk to another one: a link on a disk from elsewhere could lead there */
    if (!MoveFileExW( from, data->cFileName, PathIsPrefixW( trash_dir, from ) ? MOVEFILE_COPY_ALLOWED : 0 ))
    {
        WARN( "failed to restore %s to %s\n", debugstr_w(from), debugstr_w(data->cFileName) );
        return HRESULT_FROM_WIN32( GetLastError() );
    }
    remove_trashinfo( from );
    return S_OK;
}

/* Undo of a delete: put back the most recently deleted item that was at path */
BOOL restore_trashed_file( const WCHAR *path )
{
    LPITEMIDLIST *pidls, found = NULL;
    FILETIME newest = { 0 };
    int i, count;
    BOOL ret = FALSE;

    if (FAILED(enum_trash_items( NULL, &pidls, &count ))) return FALSE;
    for (i = 0; i < count; i++)
    {
        const WIN32_FIND_DATAW *data = get_trash_item_data( pidls[i] );

        /* the deletion date is kept as the last access time */
        if (!wcsicmp( data->cFileName, path ) && CompareFileTime( &data->ftLastAccessTime, &newest ) >= 0)
        {
            found = pidls[i];
            newest = data->ftLastAccessTime;
        }
    }
    if (found && !PathFileExistsW( path )) ret = SUCCEEDED(restore_trash_item( found ));
    for (i = 0; i < count; i++) SHFree( pidls[i] );
    SHFree( pidls );
    return ret;
}

static HRESULT erase_trash_item( LPCITEMIDLIST pidl )
{
    const WCHAR *file = (const WCHAR *)(get_trash_item_data( pidl ) + 1);
    WCHAR name[MAX_PATH + 1] = {0};
    SHFILEOPSTRUCTW op = { NULL, FO_DELETE, name, NULL, FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI };

    /* folders, and what is marked as read-only */
    if (!DeleteFileW( file ) && (!get_dos_name( file, name ) || SHFileOperationW( &op ) || op.fAnyOperationsAborted)) return E_FAIL;
    remove_trashinfo( file );
    return S_OK;
}


static HRESULT FormatDateTime(LPWSTR buffer, int size, FILETIME ft)
{
    FILETIME lft;
    SYSTEMTIME time;
    int ret;

    FileTimeToLocalFileTime(&ft, &lft);
    FileTimeToSystemTime(&lft, &time);

    ret = GetDateFormatW(LOCALE_USER_DEFAULT, DATE_SHORTDATE, &time, NULL, buffer, size);
    if (ret>0 && ret<size)
    {
        /* Append space + time without seconds */
        buffer[ret-1] = ' ';
        GetTimeFormatW(LOCALE_USER_DEFAULT, TIME_NOSECONDS, &time, NULL, &buffer[ret], size - ret);
    }

    return (ret!=0 ? E_FAIL : S_OK);
}

typedef struct tagRecycleBinMenu
{
    IContextMenu2 IContextMenu2_iface;
    LONG refCount;

    UINT cidl;
    LPITEMIDLIST *apidl;
    IShellFolder2 *folder;
} RecycleBinMenu;

static const IContextMenu2Vtbl recycleBinMenuVtbl;

static RecycleBinMenu *impl_from_IContextMenu2(IContextMenu2 *iface)
{
    return CONTAINING_RECORD(iface, RecycleBinMenu, IContextMenu2_iface);
}

static IContextMenu2* RecycleBinMenu_Constructor(UINT cidl, LPCITEMIDLIST *apidl, IShellFolder2 *folder)
{
    RecycleBinMenu *This = SHAlloc(sizeof(RecycleBinMenu));
    TRACE("(%u,%p)\n",cidl,apidl);
    This->IContextMenu2_iface.lpVtbl = &recycleBinMenuVtbl;
    This->cidl = cidl;
    This->apidl = _ILCopyaPidl(apidl,cidl);
    IShellFolder2_AddRef(folder);
    This->folder = folder;
    This->refCount = 1;
    return &This->IContextMenu2_iface;
}

static HRESULT WINAPI RecycleBinMenu_QueryInterface(IContextMenu2 *iface,
                                                    REFIID riid,
                                                    void **ppvObject)
{
    RecycleBinMenu *This = impl_from_IContextMenu2(iface);
    TRACE("(%p, %s, %p) - stub\n", This, debugstr_guid(riid), ppvObject);
    return E_NOTIMPL;
}

static ULONG WINAPI RecycleBinMenu_AddRef(IContextMenu2 *iface)
{
    RecycleBinMenu *This = impl_from_IContextMenu2(iface);
    TRACE("(%p)\n", This);
    return InterlockedIncrement(&This->refCount);

}

static ULONG WINAPI RecycleBinMenu_Release(IContextMenu2 *iface)
{
    RecycleBinMenu *This = impl_from_IContextMenu2(iface);
    UINT result;
    TRACE("(%p)\n", This);
    result = InterlockedDecrement(&This->refCount);
    if (result == 0)
    {
        TRACE("Destroying object\n");
        _ILFreeaPidl(This->apidl,This->cidl);
        IShellFolder2_Release(This->folder);
        SHFree(This);
    }
    return result;
}

static HRESULT WINAPI RecycleBinMenu_QueryContextMenu(IContextMenu2 *iface,
                                                      HMENU hmenu,
                                                      UINT indexMenu,
                                                      UINT idCmdFirst,
                                                      UINT idCmdLast,
                                                      UINT uFlags)
{
    HMENU menures = LoadMenuW(shell32_hInstance,MAKEINTRESOURCEW(MENU_RECYCLEBIN));
    if(uFlags & CMF_DEFAULTONLY)
        return E_NOTIMPL;
    else{
        UINT idMax = Shell_MergeMenus(hmenu,GetSubMenu(menures,0),indexMenu,idCmdFirst,idCmdLast,MM_SUBMENUSHAVEIDS);
        TRACE("Added %d id(s)\n",idMax-idCmdFirst);
        return MAKE_HRESULT(SEVERITY_SUCCESS, FACILITY_NULL, idMax-idCmdFirst+1);
    }
}

static void DoErase(RecycleBinMenu *This)
{
    ISFHelper *helper;
    IShellFolder2_QueryInterface(This->folder,&IID_ISFHelper,(void**)&helper);
    if(helper)
        ISFHelper_DeleteItems(helper,This->cidl,(LPCITEMIDLIST*)This->apidl);
}

static void DoRestore(RecycleBinMenu *This)
{

    /*TODO add prompts*/
    UINT i;
    for(i=0;i<This->cidl;i++)
    {
        const WIN32_FIND_DATAW *data = get_trash_item_data( This->apidl[i] );

        if(PathFileExistsW(data->cFileName))
        {
            PIDLIST_ABSOLUTE dest_pidl = ILCreateFromPathW(data->cFileName);
            WCHAR message[100];
            WCHAR caption[50];
            if(_ILIsFolder(ILFindLastID(dest_pidl)))
                LoadStringW(shell32_hInstance, IDS_RECYCLEBIN_OVERWRITEFOLDER, message, ARRAY_SIZE(message));
            else
                LoadStringW(shell32_hInstance, IDS_RECYCLEBIN_OVERWRITEFILE, message, ARRAY_SIZE(message));
            LoadStringW(shell32_hInstance, IDS_RECYCLEBIN_OVERWRITE_CAPTION, caption, ARRAY_SIZE(caption));

            if(ShellMessageBoxW(shell32_hInstance,GetActiveWindow(),message,
                                caption,MB_YESNO|MB_ICONEXCLAMATION,
                                data->cFileName)!=IDYES)
                continue;
        }
        if(SUCCEEDED(restore_trash_item(This->apidl[i])))
        {
            IPersistFolder2 *persist;
            LPITEMIDLIST root_pidl;
            PIDLIST_ABSOLUTE dest_pidl = ILCreateFromPathW(data->cFileName);
            BOOL is_folder = _ILIsFolder(ILFindLastID(dest_pidl));
            IShellFolder2_QueryInterface(This->folder,&IID_IPersistFolder2,
                                         (void**)&persist);
            IPersistFolder2_GetCurFolder(persist,&root_pidl);
            SHChangeNotify(is_folder ? SHCNE_RMDIR : SHCNE_DELETE,
                           SHCNF_IDLIST,ILCombine(root_pidl,This->apidl[i]),0);
            SHChangeNotify(is_folder ? SHCNE_MKDIR : SHCNE_CREATE,
                           SHCNF_IDLIST,dest_pidl,0);
            ILFree(dest_pidl);
            ILFree(root_pidl);
        }
    }
}

static HRESULT WINAPI RecycleBinMenu_InvokeCommand(IContextMenu2 *iface,
                                                   LPCMINVOKECOMMANDINFO pici)
{
    RecycleBinMenu *This = impl_from_IContextMenu2(iface);
    LPCSTR verb = pici->lpVerb;
    if(IS_INTRESOURCE(verb))
    {
        switch(LOWORD(verb))
        {
        case IDM_RECYCLEBIN_ERASE:
            DoErase(This);
            break;
        case IDM_RECYCLEBIN_RESTORE:
            DoRestore(This);
            break;
        default:
            return E_NOTIMPL;
        }
    }
    return S_OK;
}

static HRESULT WINAPI RecycleBinMenu_GetCommandString(IContextMenu2 *iface,
                                                      UINT_PTR idCmd,
                                                      UINT uType,
                                                      UINT *pwReserved,
                                                      LPSTR pszName,
                                                      UINT cchMax)
{
    TRACE("(%p, %Iu, %u, %p, %s, %u) - stub\n",iface,idCmd,uType,pwReserved,debugstr_a(pszName),cchMax);
    return E_NOTIMPL;
}

static HRESULT WINAPI RecycleBinMenu_HandleMenuMsg(IContextMenu2 *iface,
                                                   UINT uMsg, WPARAM wParam,
                                                   LPARAM lParam)
{
    TRACE("(%p, %u, 0x%Ix, 0x%Ix) - stub\n",iface,uMsg,wParam,lParam);
    return E_NOTIMPL;
}


static const IContextMenu2Vtbl recycleBinMenuVtbl =
{
    RecycleBinMenu_QueryInterface,
    RecycleBinMenu_AddRef,
    RecycleBinMenu_Release,
    RecycleBinMenu_QueryContextMenu,
    RecycleBinMenu_InvokeCommand,
    RecycleBinMenu_GetCommandString,
    RecycleBinMenu_HandleMenuMsg,
};

/*
 * Recycle Bin folder
 */

typedef struct tagRecycleBin
{
    IShellFolder2 IShellFolder2_iface;
    IPersistFolder2 IPersistFolder2_iface;
    ISFHelper ISFHelper_iface;
    IDropTarget IDropTarget_iface;
    LONG refCount;
    BOOL drop_files;           /* what is dragged over it are files */

    LPITEMIDLIST pidl;
} RecycleBin;

static const IShellFolder2Vtbl recycleBinVtbl;
static const IPersistFolder2Vtbl recycleBinPersistVtbl;
static const ISFHelperVtbl sfhelperVtbl;
static const IDropTargetVtbl recycleBinDropVtbl;

static inline RecycleBin *impl_from_IShellFolder2(IShellFolder2 *iface)
{
    return CONTAINING_RECORD(iface, RecycleBin, IShellFolder2_iface);
}

static RecycleBin *impl_from_IPersistFolder2(IPersistFolder2 *iface)
{
    return CONTAINING_RECORD(iface, RecycleBin, IPersistFolder2_iface);
}

static RecycleBin *impl_from_ISFHelper(ISFHelper *iface)
{
    return CONTAINING_RECORD(iface, RecycleBin, ISFHelper_iface);
}

static void RecycleBin_Destructor(RecycleBin *This);

HRESULT WINAPI RecycleBin_Constructor(IUnknown *pUnkOuter, REFIID riid, LPVOID *ppOutput)
{
    RecycleBin *obj;
    HRESULT ret;
    if (pUnkOuter)
        return CLASS_E_NOAGGREGATION;

    obj = SHAlloc(sizeof(RecycleBin));
    if (obj == NULL)
        return E_OUTOFMEMORY;
    ZeroMemory(obj, sizeof(RecycleBin));
    obj->IShellFolder2_iface.lpVtbl = &recycleBinVtbl;
    obj->IPersistFolder2_iface.lpVtbl = &recycleBinPersistVtbl;
    obj->ISFHelper_iface.lpVtbl = &sfhelperVtbl;
    obj->IDropTarget_iface.lpVtbl = &recycleBinDropVtbl;
    if (FAILED(ret = IPersistFolder2_QueryInterface(&obj->IPersistFolder2_iface, riid, ppOutput)))
    {
        RecycleBin_Destructor(obj);
        return ret;
    }
/*    InterlockedIncrement(&objCount);*/
    return S_OK;
}

static void RecycleBin_Destructor(RecycleBin *This)
{
/*    InterlockedDecrement(&objCount);*/
    SHFree(This->pidl);
    SHFree(This);
}

static HRESULT WINAPI RecycleBin_QueryInterface(IShellFolder2 *iface, REFIID riid, void **ppvObject)
{
    RecycleBin *This = impl_from_IShellFolder2(iface);
    TRACE("(%p, %s, %p)\n", This, debugstr_guid(riid), ppvObject);

    *ppvObject = NULL;
    if (IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IShellFolder)
            || IsEqualGUID(riid, &IID_IShellFolder2))
        *ppvObject = &This->IShellFolder2_iface;

    if (IsEqualGUID(riid, &IID_IPersist) || IsEqualGUID(riid, &IID_IPersistFolder)
            || IsEqualGUID(riid, &IID_IPersistFolder2))
        *ppvObject = &This->IPersistFolder2_iface;
    if (IsEqualGUID(riid, &IID_ISFHelper))
        *ppvObject = &This->ISFHelper_iface;
    if (IsEqualGUID(riid, &IID_IDropTarget))
        *ppvObject = &This->IDropTarget_iface;

    if (*ppvObject != NULL)
    {
        IUnknown_AddRef((IUnknown *)*ppvObject);
        return S_OK;
    }
    WARN("no interface %s\n", debugstr_guid(riid));
    return E_NOINTERFACE;
}

static ULONG WINAPI RecycleBin_AddRef(IShellFolder2 *iface)
{
    RecycleBin *This = impl_from_IShellFolder2(iface);
    TRACE("(%p)\n", This);
    return InterlockedIncrement(&This->refCount);
}

static ULONG WINAPI RecycleBin_Release(IShellFolder2 *iface)
{
    RecycleBin *This = impl_from_IShellFolder2(iface);
    LONG result;

    TRACE("(%p)\n", This);
    result = InterlockedDecrement(&This->refCount);
    if (result == 0)
    {
        TRACE("Destroy object\n");
        RecycleBin_Destructor(This);
    }
    return result;
}

static HRESULT WINAPI RecycleBin_ParseDisplayName(IShellFolder2 *This, HWND hwnd, LPBC pbc,
            LPOLESTR pszDisplayName, ULONG *pchEaten, LPITEMIDLIST *ppidl,
            ULONG *pdwAttributes)
{
    FIXME("stub\n");
    return E_NOTIMPL;
}

static HRESULT WINAPI RecycleBin_EnumObjects(IShellFolder2 *iface, HWND hwnd, SHCONTF grfFlags, IEnumIDList **ppenumIDList)
{
    RecycleBin *This = impl_from_IShellFolder2(iface);
    IEnumIDListImpl *list;
    LPITEMIDLIST *pidls;
    HRESULT ret = E_OUTOFMEMORY;
    int pidls_count = 0;
    int i=0;

    TRACE("(%p, %p, %lx, %p)\n", This, hwnd, grfFlags, ppenumIDList);

    *ppenumIDList = NULL;
    list = IEnumIDList_Constructor();
    if (!list)
        return E_OUTOFMEMORY;

    if (grfFlags & SHCONTF_NONFOLDERS)
    {
        if (FAILED(ret = enum_trash_items(NULL, &pidls, &pidls_count)))
            goto failed;
        for (i=0; i<pidls_count; i++)
            if (!AddToEnumList(list, pidls[i]))
                goto failed;
    }

    *ppenumIDList = &list->IEnumIDList_iface;
    return S_OK;

failed:
    IEnumIDList_Release(&list->IEnumIDList_iface);
    for (; i<pidls_count; i++)
        ILFree(pidls[i]);
    SHFree(pidls);
    return ret;
}

static HRESULT WINAPI RecycleBin_BindToObject(IShellFolder2 *This, LPCITEMIDLIST pidl, LPBC pbc, REFIID riid, void **ppv)
{
    FIXME("(%p, %p, %p, %s, %p) - stub\n", This, pidl, pbc, debugstr_guid(riid), ppv);
    return E_NOTIMPL;
}

static HRESULT WINAPI RecycleBin_BindToStorage(IShellFolder2 *This, LPCITEMIDLIST pidl, LPBC pbc, REFIID riid, void **ppv)
{
    FIXME("(%p, %p, %p, %s, %p) - stub\n", This, pidl, pbc, debugstr_guid(riid), ppv);
    return E_NOTIMPL;
}

static HRESULT WINAPI RecycleBin_CompareIDs(IShellFolder2 *iface, LPARAM lParam, LPCITEMIDLIST pidl1, LPCITEMIDLIST pidl2)
{
    RecycleBin *This = impl_from_IShellFolder2(iface);
    int ret;

    /* TODO */
    TRACE("(%p, %p, %p, %p)\n", This, (void *)lParam, pidl1, pidl2);
    if (pidl1->mkid.cb != pidl2->mkid.cb)
        return MAKE_HRESULT(SEVERITY_SUCCESS, 0, pidl1->mkid.cb - pidl2->mkid.cb);
    /* Looks too complicated, but in optimized memcpy we might get
     * a 32bit wide difference and would truncate it to 16 bit, so
     * erroneously returning equality. */
    ret = memcmp(pidl1->mkid.abID, pidl2->mkid.abID, pidl1->mkid.cb);
    if (ret < 0) ret = -1;
    if (ret > 0) ret =  1;
    return MAKE_HRESULT(SEVERITY_SUCCESS, 0, (unsigned short)ret);
}

static HRESULT WINAPI RecycleBin_CreateViewObject(IShellFolder2 *iface, HWND hwndOwner, REFIID riid, void **ppv)
{
    RecycleBin *This = impl_from_IShellFolder2(iface);
    HRESULT ret;
    TRACE("(%p, %p, %s, %p)\n", This, hwndOwner, debugstr_guid(riid), ppv);

    *ppv = NULL;
    if (IsEqualGUID(riid, &IID_IShellView))
    {
        IShellView *tmp;
        CSFV sfv;

        ZeroMemory(&sfv, sizeof(sfv));
        sfv.cbSize = sizeof(sfv);
        sfv.pshf = (IShellFolder *)&This->IShellFolder2_iface;

        TRACE("Calling SHCreateShellFolderViewEx\n");
        ret = SHCreateShellFolderViewEx(&sfv, &tmp);
        TRACE("Result: %08x, output: %p\n", (unsigned int)ret, tmp);
        *ppv = tmp;
        return ret;
    }
    else if (IsEqualGUID(riid, &IID_IDropTarget))
        return IShellFolder2_QueryInterface(iface, riid, ppv);
    else
        FIXME("invalid/unsupported interface %s\n", debugstr_guid(riid));

    return E_NOINTERFACE;
}

static HRESULT WINAPI RecycleBin_GetAttributesOf(IShellFolder2 *This, UINT cidl, LPCITEMIDLIST *apidl,
                                   SFGAOF *rgfInOut)
{
    TRACE("(%p, %d, {%p, ...}, {%lx})\n", This, cidl, apidl[0], *rgfInOut);
    *rgfInOut &= SFGAO_CANMOVE|SFGAO_CANDELETE|SFGAO_HASPROPSHEET|SFGAO_FILESYSTEM;
    return S_OK;
}

static HRESULT WINAPI RecycleBin_GetUIObjectOf(IShellFolder2 *iface, HWND hwndOwner, UINT cidl, LPCITEMIDLIST *apidl,
                      REFIID riid, UINT *rgfReserved, void **ppv)
{
    RecycleBin *This = impl_from_IShellFolder2(iface);
    *ppv = NULL;
    if(IsEqualGUID(riid, &IID_IContextMenu) || IsEqualGUID(riid, &IID_IContextMenu2))
    {
        TRACE("(%p, %p, %d, {%p, ...}, %s, %p, %p)\n", This, hwndOwner, cidl, apidl[0], debugstr_guid(riid), rgfReserved, ppv);
        *ppv = RecycleBinMenu_Constructor(cidl,apidl,&(This->IShellFolder2_iface));
        return S_OK;
    }
    FIXME("(%p, %p, %d, {%p, ...}, %s, %p, %p): stub!\n", iface, hwndOwner, cidl, apidl[0], debugstr_guid(riid), rgfReserved, ppv);

    return E_NOTIMPL;
}

static HRESULT WINAPI RecycleBin_GetDisplayNameOf(IShellFolder2 *This, LPCITEMIDLIST pidl, SHGDNF uFlags, STRRET *pName)
{
    const WIN32_FIND_DATAW *data = get_trash_item_data( pidl );

    TRACE("(%p, %p, %lx, %p)\n", This, pidl, uFlags, pName);
    pName->uType = STRRET_WSTR;
    return SHStrDupW(PathFindFileNameW(data->cFileName), &pName->pOleStr);
}

static HRESULT WINAPI RecycleBin_SetNameOf(IShellFolder2 *This, HWND hwnd, LPCITEMIDLIST pidl, LPCOLESTR pszName,
            SHGDNF uFlags, LPITEMIDLIST *ppidlOut)
{
    TRACE("\n");
    return E_FAIL; /* not supported */
}

static HRESULT WINAPI RecycleBin_GetClassID(IPersistFolder2 *This, CLSID *pClassID)
{
    TRACE("(%p, %p)\n", This, pClassID);
    if (This == NULL || pClassID == NULL)
        return E_INVALIDARG;
    *pClassID = CLSID_RecycleBin;
    return S_OK;
}

static HRESULT WINAPI RecycleBin_Initialize(IPersistFolder2 *iface, LPCITEMIDLIST pidl)
{
    RecycleBin *This = impl_from_IPersistFolder2(iface);
    TRACE("(%p, %p)\n", This, pidl);

    This->pidl = ILClone(pidl);
    if (This->pidl == NULL)
        return E_OUTOFMEMORY;
    return S_OK;
}

static HRESULT WINAPI RecycleBin_GetCurFolder(IPersistFolder2 *iface, LPITEMIDLIST *ppidl)
{
    RecycleBin *This = impl_from_IPersistFolder2(iface);
    TRACE("\n");
    *ppidl = ILClone(This->pidl);
    return S_OK;
}

static HRESULT WINAPI RecycleBin_GetDefaultSearchGUID(IShellFolder2 *iface, GUID *guid)
{
    RecycleBin *This = impl_from_IShellFolder2(iface);
    TRACE("(%p)->(%p)\n", This, guid);
    return E_NOTIMPL;
}

static HRESULT WINAPI RecycleBin_EnumSearches(IShellFolder2 *iface, IEnumExtraSearch **ppEnum)
{
    FIXME("stub\n");
    *ppEnum = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI RecycleBin_GetDefaultColumn(IShellFolder2 *iface, DWORD reserved, ULONG *sort, ULONG *display)
{
    RecycleBin *This = impl_from_IShellFolder2(iface);

    TRACE("(%p)->(%#lx, %p, %p)\n", This, reserved, sort, display);

    return E_NOTIMPL;
}

static HRESULT WINAPI RecycleBin_GetDefaultColumnState(IShellFolder2 *iface, UINT iColumn, SHCOLSTATEF *pcsFlags)
{
    RecycleBin *This = impl_from_IShellFolder2(iface);
    TRACE("(%p, %d, %p)\n", This, iColumn, pcsFlags);
    if (iColumn >= COLUMNS_COUNT)
        return E_INVALIDARG;
    *pcsFlags = RecycleBinColumns[iColumn].pcsFlags;
    return S_OK;
}

static HRESULT WINAPI RecycleBin_GetDetailsEx(IShellFolder2 *iface, LPCITEMIDLIST pidl, const SHCOLUMNID *pscid, VARIANT *pv)
{
    FIXME("stub\n");
    return E_NOTIMPL;
}

static HRESULT WINAPI RecycleBin_GetDetailsOf(IShellFolder2 *iface, LPCITEMIDLIST pidl, UINT iColumn, LPSHELLDETAILS pDetails)
{
    RecycleBin *This = impl_from_IShellFolder2(iface);
    const WIN32_FIND_DATAW *data;
    WCHAR buffer[MAX_PATH];

    TRACE("(%p, %p, %d, %p)\n", This, pidl, iColumn, pDetails);
    if (iColumn >= COLUMNS_COUNT)
        return E_FAIL;

    if (!pidl) return SHELL32_GetColumnDetails( RecycleBinColumns, iColumn, pDetails );

    if (iColumn == COLUMN_NAME)
        return RecycleBin_GetDisplayNameOf(iface, pidl, SHGDN_NORMAL, &pDetails->str);

    data = get_trash_item_data( pidl );
    switch (iColumn)
    {
        case COLUMN_DATEDEL:
            FormatDateTime(buffer, MAX_PATH, data->ftLastAccessTime);
            break;
        case COLUMN_DELFROM:
            lstrcpyW(buffer, data->cFileName);
            PathRemoveFileSpecW(buffer);
            break;
        case COLUMN_SIZE:
            StrFormatKBSizeW(((LONGLONG)data->nFileSizeHigh<<32)|data->nFileSizeLow, buffer, MAX_PATH);
            break;
        case COLUMN_MTIME:
            FormatDateTime(buffer, MAX_PATH, data->ftLastWriteTime);
            break;
        case COLUMN_TYPE:
            /* TODO */
            buffer[0] = 0;
            break;
        default:
            return E_FAIL;
    }
    
    pDetails->str.uType = STRRET_WSTR;
    return SHStrDupW(buffer, &pDetails->str.pOleStr);
}

static HRESULT WINAPI RecycleBin_MapColumnToSCID(IShellFolder2 *iface, UINT iColumn, SHCOLUMNID *pscid)
{
    RecycleBin *This = impl_from_IShellFolder2(iface);
    TRACE("(%p, %d, %p)\n", This, iColumn, pscid);
    if (iColumn>=COLUMNS_COUNT)
        return E_INVALIDARG;

    return shellfolder_map_column_to_scid(RecycleBinColumns, iColumn, pscid);
}

static const IShellFolder2Vtbl recycleBinVtbl = 
{
    /* IUnknown */
    RecycleBin_QueryInterface,
    RecycleBin_AddRef,
    RecycleBin_Release,

    /* IShellFolder */
    RecycleBin_ParseDisplayName,
    RecycleBin_EnumObjects,
    RecycleBin_BindToObject,
    RecycleBin_BindToStorage,
    RecycleBin_CompareIDs,
    RecycleBin_CreateViewObject,
    RecycleBin_GetAttributesOf,
    RecycleBin_GetUIObjectOf,
    RecycleBin_GetDisplayNameOf,
    RecycleBin_SetNameOf,

    /* IShellFolder2 */
    RecycleBin_GetDefaultSearchGUID,
    RecycleBin_EnumSearches,
    RecycleBin_GetDefaultColumn,
    RecycleBin_GetDefaultColumnState,
    RecycleBin_GetDetailsEx,
    RecycleBin_GetDetailsOf,
    RecycleBin_MapColumnToSCID
};

static HRESULT WINAPI RecycleBin_IPersistFolder2_QueryInterface(IPersistFolder2 *iface, REFIID riid,
        void **ppvObject)
{
    RecycleBin *This = impl_from_IPersistFolder2(iface);

    return IShellFolder2_QueryInterface(&This->IShellFolder2_iface, riid, ppvObject);
}

static ULONG WINAPI RecycleBin_IPersistFolder2_AddRef(IPersistFolder2 *iface)
{
    RecycleBin *This = impl_from_IPersistFolder2(iface);

    return IShellFolder2_AddRef(&This->IShellFolder2_iface);
}

static ULONG WINAPI RecycleBin_IPersistFolder2_Release(IPersistFolder2 *iface)
{
    RecycleBin *This = impl_from_IPersistFolder2(iface);

    return IShellFolder2_Release(&This->IShellFolder2_iface);
}

static const IPersistFolder2Vtbl recycleBinPersistVtbl =
{
    /* IUnknown */
    RecycleBin_IPersistFolder2_QueryInterface,
    RecycleBin_IPersistFolder2_AddRef,
    RecycleBin_IPersistFolder2_Release,

    /* IPersist */
    RecycleBin_GetClassID,
    /* IPersistFolder */
    RecycleBin_Initialize,
    /* IPersistFolder2 */
    RecycleBin_GetCurFolder
};

static HRESULT WINAPI RecycleBin_ISFHelper_QueryInterface(ISFHelper *iface, REFIID riid,
        void **ppvObject)
{
    RecycleBin *This = impl_from_ISFHelper(iface);

    return IShellFolder2_QueryInterface(&This->IShellFolder2_iface, riid, ppvObject);
}

static ULONG WINAPI RecycleBin_ISFHelper_AddRef(ISFHelper *iface)
{
    RecycleBin *This = impl_from_ISFHelper(iface);

    return IShellFolder2_AddRef(&This->IShellFolder2_iface);
}

static ULONG WINAPI RecycleBin_ISFHelper_Release(ISFHelper *iface)
{
    RecycleBin *This = impl_from_ISFHelper(iface);

    return IShellFolder2_Release(&This->IShellFolder2_iface);
}

static HRESULT WINAPI RecycleBin_GetUniqueName(ISFHelper *iface,LPWSTR lpName,
                                               UINT  uLen)
{
    return E_NOTIMPL;
}

static HRESULT WINAPI RecycleBin_AddFolder(ISFHelper * iface, HWND hwnd,
                                           LPCWSTR pwszName,
                                           LPITEMIDLIST * ppidlOut)
{
    /*Adding folders doesn't make sense in the recycle bin*/
    return E_NOTIMPL;
}

static HRESULT erase_items(HWND parent,const LPCITEMIDLIST * apidl, UINT cidl, BOOL confirm)
{
    UINT i=0;
    HRESULT ret = S_OK;
    LPITEMIDLIST recyclebin;

    if(confirm)
    {
        WCHAR arg[MAX_PATH];
        WCHAR message[100];
        WCHAR caption[50];
        switch(cidl)
        {
        case 0:
            return S_OK;
        case 1:
            {
                const WIN32_FIND_DATAW *data = get_trash_item_data( apidl[0] );
                lstrcpynW(arg,data->cFileName,MAX_PATH);
                LoadStringW(shell32_hInstance, IDS_RECYCLEBIN_ERASEITEM, message, ARRAY_SIZE(message));
                break;
            }
        default:
            {
                LoadStringW(shell32_hInstance, IDS_RECYCLEBIN_ERASEMULTIPLE, message, ARRAY_SIZE(message));
                swprintf(arg, ARRAY_SIZE(arg), L"%u", cidl);
                break;
            }

        }
        LoadStringW(shell32_hInstance, IDS_RECYCLEBIN_ERASE_CAPTION, caption, ARRAY_SIZE(caption));
        if(ShellMessageBoxW(shell32_hInstance,parent,message,caption,
                            MB_YESNO|MB_ICONEXCLAMATION,arg)!=IDYES)
            return ret;

    }
    SHGetFolderLocation(parent,CSIDL_BITBUCKET,0,0,&recyclebin);
    for (; i<cidl; i++)
    {
        if(SUCCEEDED(erase_trash_item(apidl[i])))
            SHChangeNotify(SHCNE_DELETE,SHCNF_IDLIST,
                           ILCombine(recyclebin,apidl[i]),0);
    }
    ILFree(recyclebin);
    return S_OK;
}

static HRESULT WINAPI RecycleBin_DeleteItems(ISFHelper * iface, UINT cidl,
                                             LPCITEMIDLIST * apidl)
{
    TRACE("(%p,%u,%p)\n",iface,cidl,apidl);
    return erase_items(GetActiveWindow(),apidl,cidl,TRUE);
}

static inline RecycleBin *impl_from_IDropTarget(IDropTarget *iface)
{
    return CONTAINING_RECORD(iface, RecycleBin, IDropTarget_iface);
}

static HRESULT WINAPI RecycleBin_IDropTarget_QueryInterface(IDropTarget *iface, REFIID riid, void **out)
{
    return IShellFolder2_QueryInterface(&impl_from_IDropTarget(iface)->IShellFolder2_iface, riid, out);
}

static ULONG WINAPI RecycleBin_IDropTarget_AddRef(IDropTarget *iface)
{
    return IShellFolder2_AddRef(&impl_from_IDropTarget(iface)->IShellFolder2_iface);
}

static ULONG WINAPI RecycleBin_IDropTarget_Release(IDropTarget *iface)
{
    return IShellFolder2_Release(&impl_from_IDropTarget(iface)->IShellFolder2_iface);
}

static HRESULT WINAPI RecycleBin_DragOver(IDropTarget *iface, DWORD keys, POINTL pt, DWORD *effect)
{
    *effect &= impl_from_IDropTarget(iface)->drop_files ? DROPEFFECT_MOVE : DROPEFFECT_NONE;
    return S_OK;
}

static HRESULT WINAPI RecycleBin_DragEnter(IDropTarget *iface, IDataObject *data, DWORD keys, POINTL pt, DWORD *effect)
{
    WCHAR *paths = file_drop_paths(data);

    impl_from_IDropTarget(iface)->drop_files = paths && !file_drop_has_drive(paths);
    free(paths);
    return RecycleBin_DragOver(iface, keys, pt, effect);
}

static HRESULT WINAPI RecycleBin_DragLeave(IDropTarget *iface)
{
    return S_OK;
}

/* Throws the files away without a question, and for good when Shift is held, as XP does */
static HRESULT WINAPI RecycleBin_Drop(IDropTarget *iface, IDataObject *data, DWORD keys, POINTL pt, DWORD *effect)
{
    WCHAR *paths;

    RecycleBin_DragOver(iface, keys, pt, effect);
    if (!*effect) return S_OK;
    *effect = DROPEFFECT_NONE;
    if ((paths = file_drop_paths(data)) && !file_drop_has_drive(paths))
        *effect = file_drop_start(data, paths, NULL, DROPEFFECT_MOVE,
                                  keys & MK_SHIFT ? FOF_NOCONFIRMATION : FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_WANTNUKEWARNING);
    else free(paths);
    return S_OK;
}

static const IDropTargetVtbl recycleBinDropVtbl =
{
    RecycleBin_IDropTarget_QueryInterface,
    RecycleBin_IDropTarget_AddRef,
    RecycleBin_IDropTarget_Release,
    RecycleBin_DragEnter,
    RecycleBin_DragOver,
    RecycleBin_DragLeave,
    RecycleBin_Drop,
};

static const ISFHelperVtbl sfhelperVtbl =
{
    RecycleBin_ISFHelper_QueryInterface,
    RecycleBin_ISFHelper_AddRef,
    RecycleBin_ISFHelper_Release,
    RecycleBin_GetUniqueName,
    RecycleBin_AddFolder,
    RecycleBin_DeleteItems,
};

HRESULT WINAPI SHQueryRecycleBinA(LPCSTR pszRootPath, LPSHQUERYRBINFO pSHQueryRBInfo)
{
    WCHAR wszRootPath[MAX_PATH];
    if (!pszRootPath) return SHQueryRecycleBinW(NULL, pSHQueryRBInfo);
    MultiByteToWideChar(CP_ACP, 0, pszRootPath, -1, wszRootPath, MAX_PATH);
    return SHQueryRecycleBinW(wszRootPath, pSHQueryRBInfo);
}

HRESULT WINAPI SHQueryRecycleBinW(LPCWSTR pszRootPath, LPSHQUERYRBINFO pSHQueryRBInfo)
{
    LPITEMIDLIST *apidl;
    INT cidl;
    INT i=0;
    HRESULT hr;

    TRACE("(%s, %p)\n", debugstr_w(pszRootPath), pSHQueryRBInfo);

    hr = enum_trash_items(pszRootPath, &apidl, &cidl);
    if (FAILED(hr))
        return hr;
    pSHQueryRBInfo->i64NumItems = cidl;
    pSHQueryRBInfo->i64Size = 0;
    for (; i<cidl; i++)
    {
        const WIN32_FIND_DATAW *data = get_trash_item_data( apidl[i] );
        pSHQueryRBInfo->i64Size += ((DWORDLONG)data->nFileSizeHigh << 32) + data->nFileSizeLow;
        ILFree(apidl[i]);
    }
    SHFree(apidl);
    return S_OK;
}

HRESULT WINAPI SHEmptyRecycleBinA(HWND hwnd, LPCSTR pszRootPath, DWORD dwFlags)
{
    WCHAR wszRootPath[MAX_PATH];
    if (!pszRootPath) return SHEmptyRecycleBinW(hwnd, NULL, dwFlags);
    MultiByteToWideChar(CP_ACP, 0, pszRootPath, -1, wszRootPath, MAX_PATH);
    return SHEmptyRecycleBinW(hwnd, wszRootPath, dwFlags);
}

HRESULT WINAPI SHEmptyRecycleBinW(HWND hwnd, LPCWSTR pszRootPath, DWORD dwFlags)
{
    LPITEMIDLIST *apidl;
    INT cidl;
    INT i=0;
    HRESULT ret;

    TRACE("(%p, %s, 0x%08lx)\n", hwnd, debugstr_w(pszRootPath) , dwFlags);

    ret = enum_trash_items(pszRootPath, &apidl, &cidl);
    if (FAILED(ret))
        return ret;

    ret = erase_items(hwnd,(const LPCITEMIDLIST*)apidl,cidl,!(dwFlags & SHERB_NOCONFIRMATION));
    for (;i<cidl;i++)
        ILFree(apidl[i]);
    SHFree(apidl);
    return ret;
}

/*************************************************************************
 * SHUpdateRecycleBinIcon                                [SHELL32.@]
 *
 * Undocumented
 */
HRESULT WINAPI SHUpdateRecycleBinIcon(void)
{
    FIXME("stub\n");
    return S_OK;
}
