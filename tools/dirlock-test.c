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

#include <windows.h>
#include <winternl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define NO_MORE_FILES ((NTSTATUS)0x80000006)
#define THREADS 16
#define FILES 128

static NTSTATUS (WINAPI *query_dir)( HANDLE, HANDLE, PIO_APC_ROUTINE, void *, IO_STATUS_BLOCK *,
                                    void *, ULONG, FILE_INFORMATION_CLASS, BOOLEAN, UNICODE_STRING *, BOOLEAN );
static HANDLE shared;
static LONG seen[FILES], shared_error;

static void check( BOOL ok, const char *what )
{
    if (ok) return;
    fprintf( stderr, "%s failed (last error %lu)\n", what, (unsigned long)GetLastError() );
    ExitProcess( 2 );
}

static HANDLE dir_open( const WCHAR *name )
{
    return CreateFileW( name, FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL );
}

static void touch( const WCHAR *path )
{
    HANDLE file = CreateFileW( path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL );
    check( file != INVALID_HANDLE_VALUE, "create file" );
    check( CloseHandle( file ), "close file" );
}

static void setup( const WCHAR *dir, unsigned int count )
{
    WCHAR path[MAX_PATH];
    unsigned int i;

    check( CreateDirectoryW( dir, NULL ) || GetLastError() == ERROR_ALREADY_EXISTS, "create directory" );
    for (i = count; i; i--)
    {
        swprintf( path, MAX_PATH, L"%ls\\File%05u.dat", dir, i - 1 );
        touch( path );
    }
}

static int next( HANDLE dir, const WCHAR *pattern, BOOL restart )
{
    union
    {
        ULONG align;
        char bytes[512];
    } ret;
    struct
    {
        ULONG next, index, length;
        WCHAR name[32];
    } *info = (void *)ret.bytes;
    IO_STATUS_BLOCK io;
    UNICODE_STRING mask;
    NTSTATUS status;
    unsigned int id;

    if (pattern)
    {
        mask.Length = mask.MaximumLength = wcslen( pattern ) * sizeof(WCHAR);
        mask.Buffer = (WCHAR *)pattern;
    }
    status = query_dir( dir, NULL, NULL, NULL, &io, &ret, sizeof(ret), FileNamesInformation,
                        TRUE, pattern ? &mask : NULL, restart );
    if (status == NO_MORE_FILES) return -1;
    if (status || info->length != 13 * sizeof(WCHAR) || info->next ||
        wcsncmp( info->name, L"File", 4 ) || wcsncmp( info->name + 9, L".dat", 4 ))
    {
        fprintf( stderr, "unexpected directory result: status %08lx, IO length %lu\n",
                 (unsigned long)status, (unsigned long)io.Information );
        return -2;
    }
    info->name[9] = 0;
    id = wcstoul( info->name + 4, NULL, 10 );
    return id;
}

static DWORD WINAPI stalled( void *arg )
{
    return next( arg, L"file*.dat", FALSE ) == 0 ? 0 : 1;
}

static DWORD WINAPI healthy( void *arg )
{
    HANDLE dir = dir_open( L"healthy" );
    HANDLE file;

    check( dir != INVALID_HANDLE_VALUE, "open healthy directory" );
    check( next( dir, L"file*.dat", FALSE ) == 0, "list healthy directory" );
    check( CloseHandle( dir ), "close healthy directory" );
    file = CreateFileW( L"healthy\\fILE00000.DAT", GENERIC_READ, FILE_SHARE_READ,
                        NULL, OPEN_EXISTING, 0, NULL );
    check( file != INVALID_HANDLE_VALUE && CloseHandle( file ), "look up mixed-case name" );
    touch( L"healthy\\created.txt" );
    check( DeleteFileW( L"healthy\\created.txt" ), "delete file" );
    return 0;
}

static int regression( BOOL recycle, BOOL terminate )
{
    HANDLE dir, blocked_thread, good_thread;
    DWORD result, code;
    unsigned int i;

    setup( L"blocked", 1 );
    setup( L"healthy", 1 );
    dir = dir_open( L"blocked" );
    check( dir != INVALID_HANDLE_VALUE, "open blocked directory" );
    blocked_thread = CreateThread( NULL, 0, stalled, dir, 0, NULL );
    check( blocked_thread != NULL, "create blocked thread" );
    for (i = 0; i < 500 && GetFileAttributesW( L"entered" ) == INVALID_FILE_ATTRIBUTES; i++) Sleep( 10 );
    check( i < 500, "observe preload marker" );
    if (recycle) check( CloseHandle( dir ), "close handle during scan" );

    good_thread = CreateThread( NULL, 0, healthy, NULL, 0, NULL );
    check( good_thread != NULL, "create healthy thread" );
    result = WaitForSingleObject( good_thread, 2000 );
    if (result == WAIT_OBJECT_0 && recycle)
        check( !healthy( NULL ) && !healthy( NULL ), "reuse retired directory cache slot" );
    if (terminate) check( TerminateThread( blocked_thread, 33 ), "terminate blocked thread" );
    touch( L"release" );
    check( WaitForSingleObject( blocked_thread, 5000 ) == WAIT_OBJECT_0, "join blocked thread" );
    check( GetExitCodeThread( blocked_thread, &code ) && code == (terminate ? 33 : 0), "blocked thread exit" );
    check( WaitForSingleObject( good_thread, 5000 ) == WAIT_OBJECT_0, "join healthy thread" );
    if (terminate)
        check( next( dir, L"file*.dat", TRUE ) == 0, "scan lock released after termination" );
    CloseHandle( blocked_thread );
    CloseHandle( good_thread );
    if (!recycle) CloseHandle( dir );
    if (result != WAIT_OBJECT_0)
    {
        puts( "FAIL: healthy listing/lookup/create/delete did not complete while the other listing was blocked" );
        return 1;
    }
    puts( terminate ? "PASS: no leaked scan lock after thread termination" :
          recycle ? "PASS: healthy operations and cache-slot reuse while the old directory scan was blocked" :
                    "PASS: healthy listing/lookup/create/delete completed before releasing the blocked listing" );
    return 0;
}

static DWORD WINAPI churn( void *arg )
{
    WCHAR name[32];
    unsigned int round, i;
    int n;

    while ((n = next( shared, L"file*.dat", FALSE )) >= 0)
    {
        check( n < FILES, "shared entry range" );
        InterlockedIncrement( &seen[n] );
    }
    if (n != -1) InterlockedIncrement( &shared_error );

    for (round = 0; round < 80; round++)
    {
        HANDLE dir;

        if (round % 2) swprintf( name, 32, L"thread%u", (unsigned int)(ULONG_PTR)arg );
        else wcscpy( name, L"shared" );
        dir = dir_open( name );
        check( dir != INVALID_HANDLE_VALUE, "open churn directory" );
        for (i = 0; i < 16; i++)
            check( next( dir, L"fILE*.DAT", FALSE ) == i, "stable order/casing on separate handle" );
        check( next( dir, L"fILE00021.DAT", TRUE ) == 21, "restart with a new mask" );
        check( next( dir, NULL, FALSE ) == -1, "exhaust restarted mask" );
        check( CloseHandle( dir ), "close churn directory" );
    }
    return 0;
}

static int stress(void)
{
    HANDLE threads[THREADS], slots[300];
    WCHAR name[32];
    unsigned int i;

    setup( L"shared", FILES );
    for (i = 0; i < THREADS; i++)
    {
        swprintf( name, 32, L"thread%u", i );
        setup( name, FILES );
    }
    shared = dir_open( L"shared" );
    check( shared != INVALID_HANDLE_VALUE, "open shared handle" );
    for (i = 0; i < sizeof(slots) / sizeof(*slots); i++)
    {
        slots[i] = dir_open( L"shared" );
        check( slots[i] != INVALID_HANDLE_VALUE && next( slots[i], L"fILE00004.DAT", FALSE ) == 4, "grow cache" );
    }
    for (i = 0; i < THREADS; i++)
    {
        threads[i] = CreateThread( NULL, 0, churn, (void *)(ULONG_PTR)i, 0, NULL );
        check( threads[i] != NULL, "start churn" );
    }
    for (i = 0; i < sizeof(slots) / sizeof(*slots); i++) check( CloseHandle( slots[i] ), "retire cache slots" );
    check( WaitForMultipleObjects( THREADS, threads, TRUE, 60000 ) == WAIT_OBJECT_0, "join churn threads" );
    check( !shared_error, "shared query errors" );
    for (i = 0; i < FILES; i++) check( seen[i] == 1, "shared entries returned exactly once" );
    for (i = 0; i < THREADS; i++) CloseHandle( threads[i] );
    CloseHandle( shared );
    printf( "PASS: %u threads, %u unique shared entries, %u handle-churn rounds, 300 simultaneous cache entries\n",
            THREADS, FILES, THREADS * 80 );
    return 0;
}

static int fault(void)
{
    HANDLE dir;
    IO_STATUS_BLOCK io;
    UNICODE_STRING mask;
    NTSTATUS status;
    ULONG buffer[128];

    setup( L"fault", 1 );
    dir = dir_open( L"fault" );
    check( dir != INVALID_HANDLE_VALUE, "open fault directory" );
    mask.Length = mask.MaximumLength = sizeof(L"file*.dat") - sizeof(WCHAR);
    mask.Buffer = L"file*.dat";
    status = query_dir( dir, NULL, NULL, NULL, &io, (void *)1, 512, FileNamesInformation,
                        TRUE, &mask, FALSE );
    check( status == (NTSTATUS)0xc0000005, "invalid output returned access violation" );
    mask.Buffer = (void *)1;
    status = query_dir( dir, NULL, NULL, NULL, &io, buffer, sizeof(buffer), FileNamesInformation,
                        TRUE, &mask, TRUE );
    check( status == (NTSTATUS)0xc0000005, "invalid mask storage returned access violation" );
    check( next( dir, L"file*.dat", TRUE ) == 0, "scan lock released after access violation" );
    check( CloseHandle( dir ), "close fault directory" );
    puts( "PASS: invalid user buffers did not strand the scan lock" );
    return 0;
}

static int casefold(void)
{
    HANDLE dir, file;

    setup( L"casefold\\names", 2 );
    file = CreateFileW( L"casefold\\names\\fILE00001.DAT", GENERIC_READ, FILE_SHARE_READ,
                        NULL, OPEN_EXISTING, 0, NULL );
    check( file != INVALID_HANDLE_VALUE && CloseHandle( file ), "mixed-case lookup on casefold" );
    dir = dir_open( L"casefold\\names" );
    check( dir != INVALID_HANDLE_VALUE, "open casefold directory" );
    check( next( dir, L"fILE00001.DAT", FALSE ) == 1, "casefold exact mask returned stored case" );
    check( next( dir, L"fILE*.DAT", TRUE ) == 0, "casefold restarted scan" );
    check( next( dir, NULL, FALSE ) == 1 && next( dir, NULL, FALSE ) == -1, "casefold order and exhaustion" );
    check( CloseHandle( dir ), "close casefold directory" );
    puts( "PASS: casefold: case-insensitive lookup, stored case, order and restarted mask" );
    return 0;
}

static int benchmark(void)
{
    LARGE_INTEGER freq, start, mid, end;
    unsigned int run, i, samples = 6;
    const char *count = getenv( "DIRLOCK_SAMPLES" );
    WCHAR path[64], lookup[32][64];
    WIN32_FIND_DATAW data;
    HANDLE search, file;

    /* The runner precreates the files without timing Wine's create path. */
    for (i = 0; i < 32; i++) swprintf( lookup[i], 64, L"lookup\\fILE%05u.DAT", i );
    wcscpy( path, L"listing\\*.dat" );
    if (count && *count) samples = atoi( count );
    QueryPerformanceFrequency( &freq );
    for (run = 0; run < samples; run++)
    {
        QueryPerformanceCounter( &start );
        search = FindFirstFileExW( path, FindExInfoBasic, &data, FindExSearchNameMatch, NULL, FIND_FIRST_EX_LARGE_FETCH );
        check( search != INVALID_HANDLE_VALUE, "start benchmark listing" );
        for (i = 1; FindNextFileW( search, &data ); i++);
        check( i == 10000 && GetLastError() == ERROR_NO_MORE_FILES, "listing benchmark count" );
        FindClose( search );
        QueryPerformanceCounter( &mid );
        for (i = 0; i < 100000; i++)
        {
            file = CreateFileW( lookup[i % 32], FILE_READ_ATTRIBUTES, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL );
            check( file != INVALID_HANDLE_VALUE && CloseHandle( file ), "mixed-case benchmark lookup" );
        }
        QueryPerformanceCounter( &end );
        printf( "sample %u: listing %.3f ms; lookup %.3f ms\n", run,
                1000.0 * (mid.QuadPart - start.QuadPart) / freq.QuadPart,
                1000.0 * (end.QuadPart - mid.QuadPart) / freq.QuadPart );
        fflush( stdout );
    }
    return 0;
}

static void cost_barrier( const char *marker )
{
    DWORD n;
    char ack;

    check( WriteFile( GetStdHandle( STD_OUTPUT_HANDLE ), marker, strlen( marker ), &n, NULL ) &&
           n == strlen( marker ), "write measurement marker" );
    check( ReadFile( GetStdHandle( STD_INPUT_HANDLE ), &ack, 1, &n, NULL ) && n == 1,
           "read measurement acknowledgement" );
}

static int measure_cost( const char *workload, unsigned int batches )
{
    WCHAR lookup[32][64];
    WIN32_FIND_DATAW data;
    HANDLE search, file;
    unsigned int batch, i, round, rounds, count;
    BOOL mixed = !strcmp( workload, "lookup" ), small = !strcmp( workload, "small" );
    const WCHAR *pattern = small ? L"small\\*.dat" : L"listing\\*.dat";

    for (i = 0; i < 32; i++) swprintf( lookup[i], 64, L"lookup\\fILE%05u.DAT", i );
    count = small ? 20 : 10000;
    rounds = small || mixed ? 1000 : 1;
    cost_barrier( "DIRLOCK_BEGIN\n" );
    for (batch = 0; batch < batches; batch++)
        for (round = 0; round < rounds; round++)
        {
            if (mixed)
            {
                file = CreateFileW( lookup[round % 32], FILE_READ_ATTRIBUTES, FILE_SHARE_READ,
                                    NULL, OPEN_EXISTING, 0, NULL );
                check( file != INVALID_HANDLE_VALUE && CloseHandle( file ), "mixed-case lookup" );
                continue;
            }
            search = FindFirstFileExW( pattern, FindExInfoBasic, &data, FindExSearchNameMatch,
                                       NULL, FIND_FIRST_EX_LARGE_FETCH );
            check( search != INVALID_HANDLE_VALUE, "open find handle" );
            for (i = 1; FindNextFileW( search, &data ); i++);
            check( i == count && GetLastError() == ERROR_NO_MORE_FILES, "listing count" );
            check( FindClose( search ), "close find handle" );
        }
    cost_barrier( "DIRLOCK_END\n" );
    return 0;
}

int main( int argc, char **argv )
{
    query_dir = (void *)GetProcAddress( GetModuleHandleW( L"ntdll.dll" ), "NtQueryDirectoryFile" );
    if (argc == 4 && !strcmp( argv[1], "cost" )) return measure_cost( argv[2], atoi( argv[3] ) );
    check( query_dir && argc == 2, "initialize" );
    if (!strcmp( argv[1], "blocked" )) return regression( FALSE, FALSE );
    if (!strcmp( argv[1], "recycle" )) return regression( TRUE, FALSE );
    if (!strcmp( argv[1], "terminate" )) return regression( FALSE, TRUE );
    if (!strcmp( argv[1], "stress" )) return stress();
    if (!strcmp( argv[1], "fault" )) return fault();
    if (!strcmp( argv[1], "casefold" )) return casefold();
    if (!strcmp( argv[1], "bench" )) return benchmark();
    return 2;
}
