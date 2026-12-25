/*
 * WineExplorer Desktop Environment - pipeserver.c
 *
 * A pipe server inside rundll32.exe, for test_server_token() in dwm_channel.c
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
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

#if 0
#pragma makedep testdll
#endif

#include <stdarg.h>

#include "windef.h"
#include "winbase.h"

/* rundll32 pipeserver.dll,serve PIPE: makes the pipe and waits for one client, until that has gone. The test ends a server
 * that got none. */
void CALLBACK serve( HWND hwnd, HINSTANCE instance, char *name, int show )
{
    HANDLE pipe = CreateNamedPipeA( name, PIPE_ACCESS_DUPLEX, PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT, 1, 64, 64, 0, NULL );
    DWORD size;
    char byte;

    if (pipe == INVALID_HANDLE_VALUE) ExitProcess( 1 );
    if (ConnectNamedPipe( pipe, NULL ) || GetLastError() == ERROR_PIPE_CONNECTED) ReadFile( pipe, &byte, 1, &size, NULL );
    ExitProcess( 0 );
}
