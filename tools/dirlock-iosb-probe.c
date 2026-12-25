/*
 * Probe which IO_STATUS_BLOCK fields NtQueryDirectoryFile writes on failure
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

/* Build: x86_64-w64-mingw32-gcc -o iosb-probe.exe dirlock-iosb-probe.c
 * Run in an empty writable folder on Windows and under Wine; compare the output. */

#include <windows.h>
#include <winternl.h>
#include <stdio.h>

static NTSTATUS (WINAPI *query_dir)( HANDLE, HANDLE, PIO_APC_ROUTINE, void *, IO_STATUS_BLOCK *,
                                    void *, ULONG, FILE_INFORMATION_CLASS, BOOLEAN, UNICODE_STRING *, BOOLEAN );

static void probe( const char *what, HANDLE handle, BOOLEAN restart )
{
    IO_STATUS_BLOCK io;
    ULONG buffer[256];
    NTSTATUS status;

    io.Status = 0x12345678;
    io.Information = 0xdeadbeef;
    status = query_dir( handle, NULL, NULL, NULL, &io, buffer, sizeof(buffer), FileNamesInformation,
                        TRUE, NULL, restart );
    printf( "%-28s status %08lx  io.Status %08lx%s  io.Information %#llx%s\n", what, (unsigned long)status,
            (unsigned long)io.Status, io.Status == 0x12345678 ? " (untouched)" : "",
            (unsigned long long)io.Information, io.Information == 0xdeadbeef ? " (untouched)" : "" );
}

int main(void)
{
    HANDLE dir, file, noaccess;

    query_dir = (void *)GetProcAddress( GetModuleHandleW( L"ntdll.dll" ), "NtQueryDirectoryFile" );
    CreateDirectoryW( L"iosb_dir", NULL );
    file = CreateFileW( L"iosb_dir\\a.txt", GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL );
    dir = CreateFileW( L"iosb_dir", FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL );
    noaccess = CreateFileW( L"iosb_dir", FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL );
    if (dir == INVALID_HANDLE_VALUE || file == INVALID_HANDLE_VALUE || noaccess == INVALID_HANDLE_VALUE)
    {
        printf( "setup failed: %lu\n", GetLastError() );
        return 1;
    }
    probe( "invalid handle", (HANDLE)(ULONG_PTR)0xdead0, FALSE );
    probe( "file handle (not a folder)", file, FALSE );
    probe( "folder without LIST access", noaccess, FALSE );
    probe( "event handle", CreateEventW( NULL, FALSE, FALSE, NULL ), FALSE );
    probe( "folder, first entry", dir, TRUE );
    probe( "folder, second entry", dir, FALSE );
    probe( "folder, third entry", dir, FALSE );
    probe( "folder, exhausted", dir, FALSE );
    CloseHandle( noaccess );
    CloseHandle( dir );
    CloseHandle( file );
    DeleteFileW( L"iosb_dir\\a.txt" );
    RemoveDirectoryW( L"iosb_dir" );
    return 0;
}
