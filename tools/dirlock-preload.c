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
#include <sys/prctl.h>
#include <sys/stat.h>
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

static int fd_is( int fd, const char *suffix )
{
    char proc[64], path[4096];
    size_t n = strlen( suffix );
    ssize_t len;

    snprintf( proc, sizeof(proc), "/proc/self/fd/%d", fd );
    len = readlink( proc, path, sizeof(path) );
    return len >= (ssize_t)n && !memcmp( path + len - n, suffix, n );
}

/* Elevated programs are not dumpable; check that ntdll still reaches /proc/self/fd. */
__attribute__((constructor)) static void no_dump(void)
{
    if (!getenv( "DIRLOCK_NODUMP" )) return;
    prctl( PR_SET_DUMPABLE, 0, 0, 0, 0 );
    fprintf( stderr, "dirlock: pid %d dumpable=%d\n", getpid(), prctl( PR_GET_DUMPABLE, 0, 0, 0, 0 ) );
}

/* Emulate a slow share: every entry lookup in a folder named "slow" takes 20 ms. */
static void slow_down( int fd )
{
    if (fd != AT_FDCWD && getenv( "DIRLOCK_SLOW" ) && fd_is( fd, "/slow" )) usleep( 20000 );
}

/* Assembler names avoid the clash with the prototypes from the glibc headers. */
int hook_fstatat( int fd, const char *path, void *st, int flags ) __asm__( "fstatat" );
int hook_fstatat( int fd, const char *path, void *st, int flags )
{
    int (*real)( int, const char *, void *, int ) = dlsym( RTLD_NEXT, "fstatat" );
    slow_down( fd );
    return real( fd, path, st, flags );
}

int hook_fstatat64( int fd, const char *path, void *st, int flags ) __asm__( "fstatat64" );
int hook_fstatat64( int fd, const char *path, void *st, int flags )
{
    int (*real)( int, const char *, void *, int ) = dlsym( RTLD_NEXT, "fstatat64" );
    slow_down( fd );
    return real( fd, path, st, flags );
}

/* The original ntdll stats relative names after fchdir into the folder. */
static void slow_cwd( const char *path )
{
    char cwd[4096];
    size_t len;

    if (!getenv( "DIRLOCK_SLOW" ) || path[0] == '/' || !getcwd( cwd, sizeof(cwd) )) return;
    len = strlen( cwd );
    if (len >= 5 && !strcmp( cwd + len - 5, "/slow" )) usleep( 20000 );
}

#define SLOW_STAT(name) \
int hook_##name( const char *path, void *st ) __asm__( #name ); \
int hook_##name( const char *path, void *st ) \
{ \
    int (*real)( const char *, void * ) = dlsym( RTLD_NEXT, #name ); \
    slow_cwd( path ); \
    return real( path, st ); \
}
SLOW_STAT(lstat)
SLOW_STAT(lstat64)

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
