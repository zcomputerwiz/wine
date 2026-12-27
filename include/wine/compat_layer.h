/*
 * WineExplorer: the compatibility layers that are set for a program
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

#ifndef __WINE_WINE_COMPAT_LAYER_H
#define __WINE_WINE_COMPAT_LAYER_H

#include <wchar.h>
#include "winreg.h"

/* The Compatibility page of a program (acppage, through apphelp's SdbSetPermLayerKeys) writes one value with the name of the
 * program's full path: layers with a space between them, "WINXPSP3 DISABLETHEMES". The account's layers and the computer's count
 * both. The layers for a Windows version are ntdll's (dlls/ntdll/version.c). */
static inline BOOL wine_program_has_compat_layer( const WCHAR *path, const WCHAR *layer )
{
    static const HKEY roots[] = { HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE };
    WCHAR layers[256], *p, *end;
    unsigned int i;
    DWORD size;
    HKEY key;
    LSTATUS status;

    for (i = 0; i < ARRAY_SIZE(roots); i++)
    {
        if (RegOpenKeyExW( roots[i], L"Software\\Microsoft\\Windows NT\\CurrentVersion\\AppCompatFlags\\Layers", 0,
                           KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key )) continue;
        size = sizeof(layers);
        status = RegGetValueW( key, NULL, path, RRF_RT_REG_SZ, NULL, layers, &size );
        RegCloseKey( key );
        if (status) continue;
        for (p = layers; *p; p = end)
        {
            while (*p == ' ') p++;
            for (end = p; *end && *end != ' '; end++) /* nothing */;
            if ((size_t)(end - p) == wcslen( layer ) && !wcsnicmp( p, layer, end - p )) return TRUE;
        }
    }
    return FALSE;
}

/* the running program */
static inline BOOL wine_has_compat_layer( const WCHAR *layer )
{
    WCHAR path[MAX_PATH];
    DWORD len = GetModuleFileNameW( NULL, path, ARRAY_SIZE(path) );

    return len && len < ARRAY_SIZE(path) && wine_program_has_compat_layer( path, layer );
}

#endif /* __WINE_WINE_COMPAT_LAYER_H */
