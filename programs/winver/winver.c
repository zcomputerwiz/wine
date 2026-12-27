/*
 * Windows Version Program
 *
 * Copyright 1997 by Marcel Baur (mbaur@g26.ethz.ch)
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

#include "windows.h"
#include "commctrl.h"
#include "shellapi.h"

/* WEX_RELEASE and WexReleaseGet of wexhost.h in the WineExplorer tree */
struct wex_release
{
    char name[32];
    char version[32];
    char stage[32];
    char build[16];
    char package[96];
    char text[160];
};

/* Which WineExplorer is installed; FALSE without WineExplorer. */
static BOOL get_wineexplorer_release( struct wex_release *release )
{
    DWORD (WINAPI *get_release)(struct wex_release *);
    HMODULE wexhost;
    BOOL ret;

    if (!(wexhost = LoadLibraryExA( "wexhost.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32 ))) return FALSE;
    get_release = (void *)GetProcAddress( wexhost, "WexReleaseGet" );
    ret = get_release && !get_release( release );
    FreeLibrary( wexhost );
    return ret;
}

int PASCAL WinMain (HINSTANCE inst, HINSTANCE prev, LPSTR cmdline, int show)
{
    char name[128] = "Wine ";
    struct wex_release release;
    const char * (CDECL *wine_get_version)(void);

    InitCommonControls();

    wine_get_version = (void *)GetProcAddress( GetModuleHandleA("ntdll.dll"), "wine_get_version" );
    if (wine_get_version) strcat( name, wine_get_version() );
    return !ShellAboutA( NULL, name, get_wineexplorer_release( &release ) ? release.text : NULL, 0 );
}
