/*
 * The place of a file: what probably answers, or hangs, as a whole
 *
 * Copyright 2026 WineExplorer contributors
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

#ifndef __WINE_WINE_WEX_PLACE_H
#define __WINE_WINE_WEX_PLACE_H

#include <stdarg.h>
#include <wchar.h>
#include <wctype.h>
#include "windef.h"
#include "winbase.h"

/* Who fetches pictures from several files at once (the folder windows in shell32, the desktop in wexshell) asks one place
 * for one thing at a time when it does not answer, so that a share that is gone holds up only its own files.
 *
 *   \\server\share\x, \\?\UNC\server\...   \\server       (a server that is gone is gone with all its shares)
 *   D:\a\b\x                               d:
 *   C:\a\b\c\x, Z:\a\b\c\x                 c:\a\b         (its first two folders: Linux mounts its disks and shares in places
 *                                                          like Z:\mnt\disk, and C: reaches them through links)
 *   C:\a\x                                 c:\a           (a file's folder, never the file)
 *   anything else                          local
 *
 * The answer is in lower case with single backslashes, so that places can be compared with wcscmp(). SIZE, in characters, is
 * at least 8; a longer place is cut off, which only makes two places one. */
static inline void wex_get_place( const WCHAR *path, WCHAR *place, size_t size )
{
    size_t len = 0;
    int folders;

    if (path && !wcsncmp( path, L"\\\\?\\", 4 ))
    {
        path += 4;
        if (!_wcsnicmp( path, L"UNC\\", 4 )) path += 2;  /* "C\server": the two characters before the server are skipped below */
    }
    else if (!path || path[0] != '\\' || path[1] != '\\')
    {
        if (!path || !path[0] || path[1] != ':')
        {
            wcscpy( place, L"local" );
            return;
        }
    }

    if (path[1] != ':')
    {
        place[len++] = '\\';
        place[len++] = '\\';
        for (path += 2; *path && *path != '\\' && *path != '/' && len + 1 < size; path++) place[len++] = towlower( *path );
        place[len] = 0;
        return;
    }

    place[len++] = towlower( path[0] );
    place[len++] = ':';
    folders = place[0] == 'c' || place[0] == 'z' ? 2 : 0;
    path += 2;
    while (folders--)
    {
        const WCHAR *end;

        while (*path == '\\' || *path == '/') path++;
        for (end = path; *end && *end != '\\' && *end != '/'; end++) {}
        if (!*end || len + 2 >= size) break;  /* the file itself */
        place[len++] = '\\';
        while (path < end && len + 1 < size) place[len++] = towlower( *path++ );
        path = end;
    }
    place[len] = 0;
}

#endif  /* __WINE_WINE_WEX_PLACE_H */
