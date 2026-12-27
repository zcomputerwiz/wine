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

#define WINE_COMPAT_LAYERS_KEY L"Software\\Microsoft\\Windows NT\\CurrentVersion\\AppCompatFlags\\Layers"

/* The Compatibility page of a program (acppage, through apphelp's SdbSetPermLayerKeys) writes one value with the name of the
 * program's full path: layers with a space between them, "WINXPSP3 DISABLETHEMES". The account's layers and the computer's count
 * both: key is WINE_COMPAT_LAYERS_KEY of one of them. The layers for a Windows version are ntdll's (dlls/ntdll/version.c). */
static inline BOOL wine_key_has_compat_layer( HKEY key, const WCHAR *path, const WCHAR *layer )
{
    WCHAR layers[1024], *p, *end;   /* what the page can write */
    DWORD size = sizeof(layers);

    if (RegGetValueW( key, NULL, path, RRF_RT_REG_SZ, NULL, layers, &size )) return FALSE;
    for (p = layers; *p; p = end)
    {
        while (*p == ' ') p++;
        for (end = p; *end && *end != ' '; end++) /* nothing */;
        if ((size_t)(end - p) == wcslen( layer ) && !wcsnicmp( p, layer, end - p )) return TRUE;
    }
    return FALSE;
}

/* the running program, for the account that runs it */
static inline BOOL wine_has_compat_layer( const WCHAR *layer )
{
    static const HKEY roots[] = { HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE };
    WCHAR path[MAX_PATH];
    DWORD i, len = GetModuleFileNameW( NULL, path, ARRAY_SIZE(path) );
    BOOL ret = FALSE;
    HKEY key;

    if (!len || len >= ARRAY_SIZE(path)) return FALSE;
    for (i = 0; i < ARRAY_SIZE(roots) && !ret; i++)
    {
        if (RegOpenKeyExW( roots[i], WINE_COMPAT_LAYERS_KEY, 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key )) continue;
        ret = wine_key_has_compat_layer( key, path, layer );
        RegCloseKey( key );
    }
    return ret;
}

#endif /* __WINE_WINE_COMPAT_LAYER_H */
