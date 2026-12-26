/*
 * WineExplorer: is this a Safe Mode start?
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

/* docs/SAFE_MODE.md. The boot records its mode in /run/wineexplorer/bootmode, which only root can write. That file decides whether an
 * administrator's programs are approved without a prompt, so it is read in one way only. Unix programs (the server and the
 * launcher wex-sysrun) read it with wex_boot_mode_read(). Windows programs ask their server (__wine_boot_mode in ntdll). */

#ifndef __WINE_WINE_WEX_BOOTMODE_H
#define __WINE_WINE_WEX_BOOTMODE_H

#define WEX_BOOT_NORMAL   0
#define WEX_BOOT_SAFE     1  /* Safe Mode */
#define WEX_BOOT_SAFENET  2  /* with networking */
#define WEX_BOOT_SAFECMD  3  /* with Command Prompt */

#ifndef WEX_BOOTMODE_CONSTANTS_ONLY

#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef WEX_BOOTMODE_FOLDER  /* (tests) */
#define WEX_BOOTMODE_FOLDER "/run/wineexplorer"
#endif

/* WEX_BOOT_*, or -1 while the file names no mode: there is none yet, or it is not one to believe (it has to be a regular file of
 * root's that nobody else may write, in such a folder, and no link). -1 means a normal start, but may change: the boot menu
 * writes its choice later than the first programs of a boot run */
static inline int wex_boot_mode_read(void)
{
    static const char *const names[] = { "normal", "safe", "safenet", "safecmd" };
    struct stat st;
    char buf[16];
    ssize_t n;
    int fd, i, ret = -1;

    if (lstat( WEX_BOOTMODE_FOLDER, &st ) || !S_ISDIR( st.st_mode ) || st.st_uid || (st.st_mode & 022)) return -1;
    if ((fd = open( WEX_BOOTMODE_FOLDER "/bootmode", O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC )) == -1) return -1;
    if (!fstat( fd, &st ) && S_ISREG( st.st_mode ) && !st.st_uid && !(st.st_mode & 022) &&
        (n = read( fd, buf, sizeof(buf) - 1 )) > 0)
    {
        buf[n] = 0;
        buf[strcspn( buf, "\r\n" )] = 0;
        for (i = 0; i < 4; i++) if (!strcmp( buf, names[i] )) ret = i;
    }
    close( fd );
    return ret;
}

#endif /* WEX_BOOTMODE_CONSTANTS_ONLY */

#endif /* __WINE_WINE_WEX_BOOTMODE_H */
