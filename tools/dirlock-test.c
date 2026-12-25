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

static HANDLE cwd_go, cwd_done, cwd_end, cwd_late;

static DWORD WINAPI cwd_latecomer( void *arg )
{
    WaitForSingleObject( cwd_go, INFINITE );
    healthy( NULL );
    SetEvent( cwd_done );
    WaitForSingleObject( cwd_end, INFINITE );
    return 0;
}

static DWORD WINAPI cwd_first( void *arg )
{
    HANDLE dir;

    healthy( NULL ); /* finds out that getxattrat is missing */
    healthy( NULL );
    cwd_late = CreateThread( NULL, 0, cwd_latecomer, NULL, 0, NULL );
    check( cwd_late != NULL, "create the second thread" );
    dir = dir_open( L"slow" );
    SetEvent( arg );
    while (next( dir, L"file*.dat", FALSE ) >= 0) ;
    return !CloseHandle( dir );
}

/* A thread shares the working directory of the one that created it until its own first query. That query
 * must not keep the directory in which the other one is just then. The script looks at /proc. */
static int cwd(void)
{
    HANDLE thread, busy = CreateEventW( NULL, TRUE, FALSE, NULL );
    unsigned int i;

    setup( L"healthy", 1 );
    setup( L"slow", 32 );
    cwd_go = CreateEventW( NULL, TRUE, FALSE, NULL );
    cwd_done = CreateEventW( NULL, TRUE, FALSE, NULL );
    cwd_end = CreateEventW( NULL, TRUE, FALSE, NULL );
    thread = CreateThread( NULL, 0, cwd_first, busy, 0, NULL );
    check( WaitForSingleObject( busy, 10000 ) == WAIT_OBJECT_0, "first thread is busy" );
    Sleep( 200 );
    SetEvent( cwd_go );
    check( WaitForSingleObject( cwd_done, 10000 ) == WAIT_OBJECT_0, "second thread lists" );
    check( WaitForSingleObject( thread, 0 ) == WAIT_TIMEOUT, "while the first one is still busy" );
    check( WaitForSingleObject( thread, 20000 ) == WAIT_OBJECT_0, "join first thread" );
    touch( L"check" );
    for (i = 0; i < 1000 && GetFileAttributesW( L"checked" ) == INVALID_FILE_ATTRIBUTES; i++) Sleep( 10 );
    SetEvent( cwd_end );
    check( WaitForSingleObject( cwd_late, 5000 ) == WAIT_OBJECT_0, "join second thread" );
    return i == 1000;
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

static NTSTATUS (WINAPI *query_process)( HANDLE, ULONG, void *, ULONG, ULONG * );
static NTSTATUS (WINAPI *query_object)( HANDLE, ULONG, void *, ULONG, ULONG * );

struct basic_info
{
    NTSTATUS exit_status;
    void *peb;
    ULONG_PTR affinity;
    LONG priority;
    ULONG_PTR pid, parent;
};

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
    if (!strcmp( workload, "server" ))
    {
        struct basic_info basic;
        ULONG len;

        cost_barrier( "DIRLOCK_BEGIN\n" );
        for (batch = 0; batch < batches; batch++)
            for (round = 0; round < 100000; round++)
                check( !query_process( GetCurrentProcess(), 0, &basic, sizeof(basic), &len ), "server call" );
        cost_barrier( "DIRLOCK_END\n" );
        return 0;
    }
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

/* One fixed-size reply, one reply with data, and handle create/close; no heap use,
 * so a thread ended inside cannot hold a lock that the survivors need. */
static BOOL server_round( HANDLE event )
{
    struct basic_info basic;
    union
    {
        UNICODE_STRING name;
        WCHAR buffer[256];
    } info;
    ULONG len;
    HANDLE dup;
    BOOL ok;

    ok = !query_process( GetCurrentProcess(), 0, &basic, sizeof(basic), &len ) &&
         basic.pid == GetCurrentProcessId();
    ok = !query_object( event, 1, &info, sizeof(info), &len ) && ok &&
         info.name.Length >= 36 &&
         !memcmp( info.name.Buffer + info.name.Length / 2 - 18, L"dirlock_kill_event", 36 );
    if (!DuplicateHandle( GetCurrentProcess(), event, GetCurrentProcess(), &dup, 0, FALSE, DUPLICATE_SAME_ACCESS ))
        return FALSE;
    ok = WaitForSingleObject( dup, 0 ) == WAIT_OBJECT_0 && ok;
    return CloseHandle( dup ) && ok;
}

static HANDLE kill_event;
static LONG stop_callers, bad_replies, survivor_rounds, victims_running;

static DWORD WINAPI survivor( void *arg )
{
    while (!stop_callers)
    {
        if (!server_round( kill_event )) InterlockedIncrement( &bad_replies );
        InterlockedIncrement( &survivor_rounds );
    }
    return 0;
}

static DWORD WINAPI victim( void *arg )
{
    InterlockedIncrement( &victims_running );
    for (;;) if (!server_round( kill_event )) InterlockedIncrement( &bad_replies );
    return 0;
}

static int killcalls(void)
{
    HANDLE survivors[4], victims[4];
    /* a terminated thread leaves its stacks behind: too many for a 32-bit address space */
    const unsigned int rounds = sizeof(void *) == 4 ? 100 : 2000;
    unsigned int round, i;
    LONG before;

    kill_event = CreateEventW( NULL, TRUE, TRUE, L"dirlock_kill_event" );
    check( kill_event != NULL, "create named event" );
    for (i = 0; i < 4; i++) check( (survivors[i] = CreateThread( NULL, 0, survivor, NULL, 0, NULL )) != NULL,
                                   "start survivor" );
    for (round = 0; round < rounds; round++)
    {
        victims_running = 0;
        for (i = 0; i < 4; i++) check( (victims[i] = CreateThread( NULL, 0, victim, NULL, 0, NULL )) != NULL,
                                       "start victim" );
        /* Kill only after thread startup, which may hold the loader lock. */
        while (victims_running < 4) Sleep( 0 );
        if (round & 1) Sleep( 0 );
        for (i = 0; i < 4; i++) check( TerminateThread( victims[i], 9 ), "terminate victim" );
        check( WaitForMultipleObjects( 4, victims, TRUE, 10000 ) == WAIT_OBJECT_0, "victims ended" );
        for (i = 0; i < 4; i++) CloseHandle( victims[i] );
        if (round % 250 == 0)
        {
            printf( "round %u, survivor rounds %ld, bad %ld\n", round, survivor_rounds, bad_replies );
            fflush( stdout );
        }
    }
    before = survivor_rounds;
    Sleep( 200 );
    check( survivor_rounds > before, "survivors still get replies" );
    stop_callers = 1;
    check( WaitForMultipleObjects( 4, survivors, TRUE, 10000 ) == WAIT_OBJECT_0, "join survivors" );
    check( !bad_replies, "no wrong or lost replies" );
    printf( "PASS: %u rounds, %u terminated callers, %ld correct survivor rounds\n", rounds, 4 * rounds, survivor_rounds );
    return 0;
}

static int list_batch( HANDLE dir, BOOL single, BOOL restart, LONG *counts, double *ms )
{
    union
    {
        ULONG align;
        char bytes[8192];
    } ret;
    struct
    {
        ULONG next, index, length;
        WCHAR name[1];
    } *info;
    LARGE_INTEGER freq, start, end;
    IO_STATUS_BLOCK io;
    UNICODE_STRING mask;
    NTSTATUS status;
    WCHAR name[32];
    ULONG pos = 0;
    int n = 0;

    mask.Length = mask.MaximumLength = sizeof(L"file*.dat") - sizeof(WCHAR);
    mask.Buffer = (WCHAR *)L"file*.dat";
    QueryPerformanceFrequency( &freq );
    QueryPerformanceCounter( &start );
    status = query_dir( dir, NULL, NULL, NULL, &io, &ret, sizeof(ret), FileNamesInformation, single, &mask, restart );
    QueryPerformanceCounter( &end );
    *ms = 1000.0 * (end.QuadPart - start.QuadPart) / freq.QuadPart;
    if (status == NO_MORE_FILES) return -1;
    if (status) return -2;
    if (restart) memset( counts, 0, FILES * sizeof(*counts) );
    for (;;)
    {
        info = (void *)(ret.bytes + pos);
        if (info->length != 13 * sizeof(WCHAR)) return -2;
        memcpy( name, info->name, info->length );
        name[9] = 0;
        counts[wcstoul( name + 4, NULL, 10 ) % FILES]++;
        n++;
        if (!info->next) return n;
        pos += info->next;
    }
}

/* The preload makes each fstatat in "slow" take 20 ms. */
static int slow(void)
{
    LONG counts[FILES];
    double ms, worst;
    int pass, calls, n, i;
    HANDLE dir;

    setup( L"slow", 30 );
    for (pass = 0; pass < 2; pass++)
    {
        dir = dir_open( L"slow" );
        check( dir != INVALID_HANDLE_VALUE, "open slow directory" );
        memset( counts, 0, sizeof(counts) );
        calls = 0;
        worst = 0;
        /* The third call restarts the scan in the middle. */
        for (i = 0; (n = list_batch( dir, pass, i == 2, counts, &ms )) >= 0; i++)
        {
            if (i != 0 && i != 2 && ms > worst) worst = ms;
            calls++;
        }
        check( n == -1, "slow query status" );
        for (i = 0; i < 30; i++) check( counts[i] == 1, "slow entries returned exactly once after restart" );
        check( pass || calls >= 10, "full-buffer query returned early" );
        check( !pass || calls == 32, "single-entry query count" );
        check( worst < 250, "bounded query time" );
        printf( "PASS: %s: %d calls, longest call after the first reads %.1f ms\n",
                pass ? "single_entry" : "full buffer", calls, worst );
        CloseHandle( dir );
    }
    return 0;
}

typedef struct
{
    ULONG next, index;
    LARGE_INTEGER times[4], eof, alloc;
    ULONG attr, name_len, ea;
    CCHAR short_len;
    WCHAR short_name[12];
    LARGE_INTEGER id;
    WCHAR name[1];
} id_both_info;

static void print_rows( const WCHAR *path )
{
    static union
    {
        ULONGLONG align;
        char bytes[65536];
    } ret;
    id_both_info *info;
    IO_STATUS_BLOCK io;
    NTSTATUS status;
    BOOL restart = TRUE;
    HANDLE dir = dir_open( path );
    ULONG pos;

    if (dir == INVALID_HANDLE_VALUE)
    {
        printf( "%ls: open error %lu\n", path, GetLastError() );
        return;
    }
    for (;; restart = FALSE)
    {
        status = query_dir( dir, NULL, NULL, NULL, &io, &ret, sizeof(ret), 37, FALSE, NULL, restart );
        if (status)
        {
            printf( "%ls: status %08lx\n", path, (unsigned long)status );
            break;
        }
        for (pos = 0;; pos += info->next)
        {
            info = (id_both_info *)(ret.bytes + pos);
            printf( "%ls\\%.*ls attr %08lx tag %08lx short '%.*ls' id %s size %lld\n", path,
                    (int)(info->name_len / 2), info->name, info->attr, info->ea,
                    (int)(info->short_len / 2), info->short_name, info->id.QuadPart ? "set" : "zero",
                    (info->attr & FILE_ATTRIBUTE_DIRECTORY) ? -1LL : info->eof.QuadPart );
            if (!info->next) break;
        }
    }
    CloseHandle( dir );
}

static void make( const WCHAR *path, DWORD attr )
{
    HANDLE file = CreateFileW( path, GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL );
    check( file != INVALID_HANDLE_VALUE && CloseHandle( file ), "create row file" );
    if (attr) check( SetFileAttributesW( path, attr ), "set attributes" );
}

/* The runner adds links, a 255-byte name, a folder without search permission
 * and a tmpfs mount under ..\rows before this runs. */
static int attrs(void)
{
    struct
    {
        ULONG tag;
        USHORT len, reserved, sub_off, sub_len, print_off, print_len;
        WCHAR path[1200];
    } rp;
    WCHAR full[MAX_PATH];
    HANDLE dir;
    DWORD n;

    make( L"..\\rows\\hidden.txt", FILE_ATTRIBUTE_HIDDEN );
    make( L"..\\rows\\system.txt", FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_HIDDEN );
    make( L"..\\rows\\.dotfile", 0 );
    make( L"..\\rows\\mnt\\inmount.txt", 0 );
    CreateDirectoryW( L"..\\rows\\sysdir", NULL );
    check( SetFileAttributesW( L"..\\rows\\sysdir", FILE_ATTRIBUTE_SYSTEM ), "system folder" );
    CreateDirectoryW( L"..\\rows\\junction", NULL );
    check( GetFullPathNameW( L"..\\rows\\sub", MAX_PATH, full, NULL ) > 0, "full path" );
    memset( &rp, 0, sizeof(rp) );
    swprintf( rp.path, 600, L"\\??\\%ls", full );
    rp.sub_len = wcslen( rp.path ) * sizeof(WCHAR);
    rp.print_off = rp.sub_len + sizeof(WCHAR);
    wcscpy( rp.path + rp.print_off / sizeof(WCHAR), full );
    rp.print_len = wcslen( full ) * sizeof(WCHAR);
    rp.tag = IO_REPARSE_TAG_MOUNT_POINT;
    rp.len = 8 + rp.print_off + rp.print_len + sizeof(WCHAR);
    dir = CreateFileW( L"..\\rows\\junction", GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
                       FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL );
    check( dir != INVALID_HANDLE_VALUE, "open junction" );
    if (DeviceIoControl( dir, FSCTL_SET_REPARSE_POINT, &rp, 8 + rp.len, NULL, 0, &n, NULL ))
        puts( "reparse point set" );
    else
        printf( "reparse point error %lu\n", GetLastError() );
    CloseHandle( dir );
    print_rows( L"..\\rows" );
    print_rows( L"..\\rows\\noexec" );
    print_rows( L"..\\rows\\linkdir" );
    print_rows( L"..\\rows\\mnt" );
    return 0;
}

static LONG contend_stop, listings;

static DWORD WINAPI lister( void *arg )
{
    WIN32_FIND_DATAW data;
    HANDLE search;

    while (!contend_stop)
    {
        search = FindFirstFileW( L"listing\\*.dat", &data );
        check( search != INVALID_HANDLE_VALUE, "contend listing" );
        while (FindNextFileW( search, &data ));
        FindClose( search );
        InterlockedIncrement( &listings );
    }
    return 0;
}

/* Each open misses the fd cache, so GetFileSizeEx takes fd_cache_mutex for a server call. */
static DWORD WINAPI opener( void *arg )
{
    double *worst = arg;
    LARGE_INTEGER freq, start, end, size;
    HANDLE file;
    unsigned int i;
    double ms;

    QueryPerformanceFrequency( &freq );
    for (i = 0; i < 2000; i++)
    {
        QueryPerformanceCounter( &start );
        file = CreateFileW( L"small\\File00000.dat", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                            NULL, OPEN_EXISTING, 0, NULL );
        check( file != INVALID_HANDLE_VALUE && GetFileSizeEx( file, &size ) && CloseHandle( file ), "contend open" );
        QueryPerformanceCounter( &end );
        ms = 1000.0 * (end.QuadPart - start.QuadPart) / freq.QuadPart;
        if (ms > *worst) *worst = ms;
    }
    return 0;
}

static int contend(void)
{
    LARGE_INTEGER freq, start, end;
    HANDLE threads[4], list = NULL;
    double worst[4], max;
    unsigned int pass, i;

    QueryPerformanceFrequency( &freq );
    for (pass = 0; pass < 2; pass++)
    {
        contend_stop = 0;
        listings = 0;
        if (pass)
        {
            check( (list = CreateThread( NULL, 0, lister, NULL, 0, NULL )) != NULL, "start lister" );
            Sleep( 100 );
        }
        QueryPerformanceCounter( &start );
        for (i = 0; i < 4; i++)
        {
            worst[i] = 0;
            check( (threads[i] = CreateThread( NULL, 0, opener, &worst[i], 0, NULL )) != NULL, "start opener" );
        }
        check( WaitForMultipleObjects( 4, threads, TRUE, 120000 ) == WAIT_OBJECT_0, "join openers" );
        QueryPerformanceCounter( &end );
        contend_stop = 1;
        if (list) check( WaitForSingleObject( list, 60000 ) == WAIT_OBJECT_0, "join lister" );
        for (i = 0, max = 0; i < 4; i++)
        {
            if (worst[i] > max) max = worst[i];
            CloseHandle( threads[i] );
        }
        printf( "%s: %.0f opens/s, slowest open %.2f ms, listings %ld\n", pass ? "with lister" : "alone",
                8000.0 * freq.QuadPart / (end.QuadPart - start.QuadPart), max, listings );
    }
    return 0;
}

int main( int argc, char **argv )
{
    query_dir = (void *)GetProcAddress( GetModuleHandleW( L"ntdll.dll" ), "NtQueryDirectoryFile" );
    query_process = (void *)GetProcAddress( GetModuleHandleW( L"ntdll.dll" ), "NtQueryInformationProcess" );
    query_object = (void *)GetProcAddress( GetModuleHandleW( L"ntdll.dll" ), "NtQueryObject" );
    if (argc == 4 && !strcmp( argv[1], "cost" )) return measure_cost( argv[2], atoi( argv[3] ) );
    check( query_dir && argc == 2, "initialize" );
    if (!strcmp( argv[1], "killcalls" )) return killcalls();
    if (!strcmp( argv[1], "cwd" )) return cwd();
    if (!strcmp( argv[1], "slow" )) return slow();
    if (!strcmp( argv[1], "attrs" )) return attrs();
    if (!strcmp( argv[1], "contend" )) return contend();
    if (!strcmp( argv[1], "blocked" )) return regression( FALSE, FALSE );
    if (!strcmp( argv[1], "recycle" )) return regression( TRUE, FALSE );
    if (!strcmp( argv[1], "terminate" )) return regression( FALSE, TRUE );
    if (!strcmp( argv[1], "stress" )) return stress();
    if (!strcmp( argv[1], "fault" )) return fault();
    if (!strcmp( argv[1], "casefold" )) return casefold();
    if (!strcmp( argv[1], "bench" )) return benchmark();
    return 2;
}
