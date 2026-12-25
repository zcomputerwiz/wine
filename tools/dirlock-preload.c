/*
 * Copyright 2026 Wine contributors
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

#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void wait_for_release( int fd )
{
    static atomic_int blocked;
    const char *signal = getenv( "DIRLOCK_ENTERED" );
    const char *release = getenv( "DIRLOCK_RELEASE" );
    char proc[64], path[4096];
    ssize_t len;
    int marker, i;

    if (!signal || !release || atomic_load( &blocked )) return;
    snprintf( proc, sizeof(proc), "/proc/self/fd/%d", fd );
    len = readlink( proc, path, sizeof(path) );
    if (len < 8 || memcmp( path + len - 8, "/blocked", 8 )) return;
    if (atomic_exchange( &blocked, 1 )) return;

    marker = open( signal, O_WRONLY | O_CREAT | O_EXCL, 0600 );
    if (marker == -1) _exit( 91 );
    close( marker );
    for (i = 0; i < 3000; i++)
    {
        if (!access( release, F_OK )) return;
        usleep( 10000 );
    }
    _exit( 92 );
}

int fchdir( int fd )
{
    int (*real_fchdir)( int ) = dlsym( RTLD_NEXT, "fchdir" );
    wait_for_release( fd );
    return real_fchdir( fd );
}

int faccessat( int fd, const char *path, int mode, int flags )
{
    int (*real_faccessat)( int, const char *, int, int ) = dlsym( RTLD_NEXT, "faccessat" );
    if (fd != AT_FDCWD && flags == AT_EACCESS && mode == X_OK && !strcmp( path, "." ))
        wait_for_release( fd );
    return real_faccessat( fd, path, mode, flags );
}
