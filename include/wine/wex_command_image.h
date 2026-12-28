/*
 * WineExplorer: which program a command line starts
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

#ifndef __WINE_WINE_WEX_COMMAND_IMAGE_H
#define __WINE_WINE_WEX_COMMAND_IMAGE_H

#include <stdlib.h>

#include "windef.h"
#include "winbase.h"

/* The image CreateProcess would run for this command line: a quoted name, or the shortest prefix up to a blank
 * that names a file (".exe" added when there is no extension). *args, if wanted, points to what follows it in cmd,
 * without the blanks. */
static inline BOOL wex_command_image( const WCHAR *cmd, WCHAR *path, DWORD size, const WCHAR **args )
{
    const WCHAR *p, *end = NULL;
    WCHAR *name;
    BOOL found = FALSE;
    DWORD len;

    while (*cmd == ' ' || *cmd == '\t') cmd++;
    if (!(name = malloc( (lstrlenW( cmd ) + 1) * sizeof(WCHAR) ))) return FALSE;
    if (*cmd == '"')
    {
        for (p = cmd + 1; *p && *p != '"'; p++) ;
        len = p - (cmd + 1);
        memcpy( name, cmd + 1, len * sizeof(WCHAR) );
        name[len] = 0;
        found = SearchPathW( NULL, name, L".exe", size, path, NULL ) != 0;
        end = *p ? p + 1 : p;
    }
    else
    {
        for (p = cmd; ; p++)
        {
            if (*p && *p != ' ' && *p != '\t') continue;
            len = p - cmd;
            memcpy( name, cmd, len * sizeof(WCHAR) );
            name[len] = 0;
            if (len && SearchPathW( NULL, name, L".exe", size, path, NULL ) != 0)
            {
                DWORD attr = GetFileAttributesW( path );
                if (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY))
                {
                    found = TRUE;
                    end = p;
                    break;
                }
            }
            if (!*p) break;
        }
    }
    free( name );
    if (found && args)
    {
        while (*end == ' ' || *end == '\t') end++;
        *args = end;
    }
    return found;
}

#endif
