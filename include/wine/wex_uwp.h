/*
 * WineExplorer - wex_uwp.h
 *
 * Whether packaged applications may be installed and started, for the activation manager (twinapi.appcore), the shell
 * (the Start menu) and wexappx.
 *
 * Copyright 2027 WineExplorer contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#ifndef __WINE_WEX_UWP_H
#define __WINE_WEX_UWP_H

#include "windef.h"
#include "winbase.h"
#include "winreg.h"

/* They may, unless Software\WineExplorer\Shell, UwpCompatibility says something else: the user's value counts before the
 * computer's, and one that is there is "on" only as the DWORD 1. It is a switch, no boundary (every program of the user
 * can set it), and is read by programs only: a user's server may hold an older copy of the hive than session 0. */
static inline BOOL wex_uwp_enabled(void)
{
    static const WCHAR key[] = L"Software\\WineExplorer\\Shell", name[] = L"UwpCompatibility";
    DWORD value = 0, size = sizeof(value);
    LSTATUS ret;

    ret = RegGetValueW( HKEY_CURRENT_USER, key, name, RRF_RT_REG_DWORD, NULL, &value, &size );
    if (ret == ERROR_FILE_NOT_FOUND)
    {
        size = sizeof(value);
        ret = RegGetValueW( HKEY_LOCAL_MACHINE, key, name, RRF_RT_REG_DWORD | RRF_SUBKEY_WOW6464KEY, NULL, &value, &size );
        if (ret == ERROR_FILE_NOT_FOUND) return TRUE;
    }
    return !ret && value == 1;
}

#endif /* __WINE_WEX_UWP_H */
