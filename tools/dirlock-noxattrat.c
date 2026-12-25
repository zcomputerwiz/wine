/*
 * Run a command with getxattrat (system call 464) answering ENOSYS
 *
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
#include <errno.h>
#include <stddef.h>
#include <stdio.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <sys/prctl.h>
#include <unistd.h>

/* Kernels before 6.13 lack getxattrat; this forces ntdll onto the
 * /proc/self/fd pathname fallback that those installations take. */
int main( int argc, char **argv )
{
    struct sock_filter filter[] =
    {
        BPF_STMT( BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, arch) ),
        BPF_JUMP( BPF_JMP | BPF_JEQ | BPF_K, AUDIT_ARCH_X86_64, 1, 0 ),
        BPF_JUMP( BPF_JMP | BPF_JEQ | BPF_K, AUDIT_ARCH_I386, 0, 3 ),
        BPF_STMT( BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr) ),
        BPF_JUMP( BPF_JMP | BPF_JEQ | BPF_K, 464, 0, 1 ),
        BPF_STMT( BPF_RET | BPF_K, SECCOMP_RET_ERRNO | ENOSYS ),
        BPF_STMT( BPF_RET | BPF_K, SECCOMP_RET_ALLOW ),
    };
    struct sock_fprog prog = { sizeof(filter) / sizeof(*filter), filter };

    if (argc < 2) return 2;
    if (prctl( PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0 ) || prctl( PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &prog ))
    {
        perror( "seccomp" );
        return 2;
    }
    execvp( argv[1], argv + 1 );
    perror( argv[1] );
    return 127;
}
