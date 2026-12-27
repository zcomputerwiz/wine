/*
 * Unit test suite for the files that a job makes and replaces
 *
 * Copyright 2026 WineExplorer contributors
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

#include <stdio.h>

#define COBJMACROS

#include "wine/test.h"
#include "bits.h"

static IBackgroundCopyManager *manager;
static WCHAR dir[MAX_PATH];         /* a folder of this test alone */

static const WCHAR *path_of( const WCHAR *name )
{
    static WCHAR buffer[8][MAX_PATH];
    static unsigned int next;
    WCHAR *ret = buffer[next++ % ARRAY_SIZE(buffer)];

    swprintf( ret, MAX_PATH, L"%s\\%s", dir, name );
    return ret;
}

static void write_file( const WCHAR *name, const char *content )
{
    HANDLE file;
    DWORD size;

    file = CreateFileW( path_of( name ), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL );
    ok( file != INVALID_HANDLE_VALUE, "%s: got error %lu\n", debugstr_w(name), GetLastError() );
    WriteFile( file, content, strlen( content ), &size, NULL );
    CloseHandle( file );
}

#define check_file( name, content ) check_file_( __LINE__, name, content )
static void check_file_( int line, const WCHAR *name, const char *content )
{
    char buf[256];
    DWORD size = 0;
    HANDLE file;

    file = CreateFileW( path_of( name ), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL );
    if (!content)
    {
        ok_(__FILE__, line)( file == INVALID_HANDLE_VALUE, "%s is there\n", debugstr_w(name) );
        if (file != INVALID_HANDLE_VALUE) CloseHandle( file );
        return;
    }
    ok_(__FILE__, line)( file != INVALID_HANDLE_VALUE, "%s: got error %lu\n", debugstr_w(name), GetLastError() );
    if (file == INVALID_HANDLE_VALUE) return;
    ReadFile( file, buf, sizeof(buf) - 1, &size, NULL );
    buf[size] = 0;
    ok_(__FILE__, line)( !strcmp( buf, content ), "%s: got %s\n", debugstr_w(name), debugstr_a(buf) );
    CloseHandle( file );
}

/* the temporary files in a folder below ours, and the first of them */
static unsigned int temp_files( const WCHAR *folder, WIN32_FIND_DATAW *data, BOOL delete )
{
    unsigned int count = 0;
    WIN32_FIND_DATAW tmp;
    WCHAR name[MAX_PATH];
    HANDLE find;

    swprintf( name, ARRAY_SIZE(name), L"%s%sBIT*.tmp", folder, folder[0] ? L"\\" : L"" );
    find = FindFirstFileW( path_of( name ), &tmp );
    if (find == INVALID_HANDLE_VALUE) return 0;
    do
    {
        if (!count++ && data) *data = tmp;
        if (delete)
        {
            swprintf( name, ARRAY_SIZE(name), L"%s%s%s", folder, folder[0] ? L"\\" : L"", tmp.cFileName );
            ok( DeleteFileW( path_of( name ) ), "got error %lu\n", GetLastError() );
        }
    } while (FindNextFileW( find, &tmp ));
    FindClose( find );
    return count;
}

static IBackgroundCopyJob *create_job(void)
{
    IBackgroundCopyJob *job;
    HRESULT hr;
    GUID id;

    hr = IBackgroundCopyManager_CreateJob( manager, L"winetest local", BG_JOB_TYPE_DOWNLOAD, &id, &job );
    ok( hr == S_OK, "got %#lx\n", hr );
    if (hr != S_OK) return NULL;
    IBackgroundCopyJob_SetPriority( job, BG_JOB_PRIORITY_FOREGROUND );
    return job;
}

static void add_file( IBackgroundCopyJob *job, const WCHAR *source, const WCHAR *target )
{
    HRESULT hr = IBackgroundCopyJob_AddFile( job, path_of( source ), path_of( target ) );
    ok( hr == S_OK, "got %#lx\n", hr );
}

static BG_JOB_STATE get_state( IBackgroundCopyJob *job )
{
    BG_JOB_STATE state = -1;
    HRESULT hr = IBackgroundCopyJob_GetState( job, &state );
    ok( hr == S_OK, "got %#lx\n", hr );
    return state;
}

static BG_JOB_STATE run_job( IBackgroundCopyJob *job )
{
    BG_JOB_STATE state = -1;
    DWORD start = GetTickCount();
    HRESULT hr;

    hr = IBackgroundCopyJob_Resume( job );
    ok( hr == S_OK, "got %#lx\n", hr );
    while (GetTickCount() - start < 30000)
    {
        state = get_state( job );
        if (state == BG_JOB_STATE_TRANSFERRED || state == BG_JOB_STATE_ERROR ||
            state == BG_JOB_STATE_TRANSIENT_ERROR) break;
        Sleep( 20 );
    }
    return state;
}

/* a job that has transferred "source" for the target */
static IBackgroundCopyJob *transferred_job( const WCHAR *target )
{
    IBackgroundCopyJob *job;
    BG_JOB_STATE state;

    if (!(job = create_job())) return NULL;
    add_file( job, L"source", target );
    state = run_job( job );
    ok( state == BG_JOB_STATE_TRANSFERRED, "got state %d\n", state );
    return job;
}

static void finish_job( IBackgroundCopyJob *job )
{
    IBackgroundCopyJob_Cancel( job );
    IBackgroundCopyJob_Release( job );
}

static void test_names(void)
{
    WCHAR local[MAX_PATH], url[2300];
    IBackgroundCopyJob *job;
    unsigned int i;
    HRESULT hr;

    static const struct
    {
        const WCHAR *remote;        /* NULL: the source file */
        const WCHAR *local;         /* below the folder with a leading '*' */
        HRESULT hr;
    }
    tests[] =
    {
        { NULL, L"relative", E_INVALIDARG },
        { NULL, L"", E_INVALIDARG },
        { NULL, L"*", E_INVALIDARG },
        { NULL, L"file://C:\\x", E_INVALIDARG },
        { L"", L"*n", E_INVALIDARG },
        { L"nonsense", L"*n", E_INVALIDARG },
        { L"ftp://127.0.0.1/a", L"*n", E_INVALIDARG },
        { L"\\\\.\\pipe\\winetest", L"*n", E_INVALIDARG },
        { NULL, L"*missing\\n", 0x8007010b /* ERROR_DIRECTORY */ },
        { NULL, L"*n<1", 0x8007007b /* ERROR_INVALID_NAME */ },
        { NULL, L"*folder", E_ACCESSDENIED },
        { NULL, L"*readonly", E_ACCESSDENIED },
        { NULL, L"*n", S_OK },
        { NULL, L"*folder\\..\\n", S_OK },
        { L"http://127.0.0.1/a", L"*n", S_OK },
        { L"HTTPS://127.0.0.1/a", L"*n", S_OK },
        { L"file:///C:/no such/source", L"*n", S_OK },
        { L"C:\\no such\\source", L"*n", S_OK },
    };

    CreateDirectoryW( path_of( L"folder" ), NULL );
    write_file( L"readonly", "read only" );
    SetFileAttributesW( path_of( L"readonly" ), FILE_ATTRIBUTE_READONLY );

    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        winetest_push_context( "%u", i );
        if ((job = create_job()))
        {
            if (tests[i].local[0] == '*') lstrcpyW( local, path_of( tests[i].local + 1 ) );
            else lstrcpyW( local, tests[i].local );
            hr = IBackgroundCopyJob_AddFile( job, tests[i].remote ? tests[i].remote : path_of( L"source" ), local );
            ok( hr == tests[i].hr, "got %#lx, expected %#lx\n", hr, tests[i].hr );
            ok( temp_files( L"", NULL, FALSE ) == (hr == S_OK), "got %u temporary files\n",
                temp_files( L"", NULL, FALSE ) );
            hr = IBackgroundCopyJob_Cancel( job );
            ok( hr == S_OK, "got %#lx\n", hr );
            ok( !temp_files( L"", NULL, FALSE ), "got temporary files\n" );
            IBackgroundCopyJob_Release( job );
        }
        winetest_pop_context();
    }
    SetFileAttributesW( path_of( L"readonly" ), FILE_ATTRIBUTE_NORMAL );
    DeleteFileW( path_of( L"readonly" ) );
    RemoveDirectoryW( path_of( L"folder" ) );

    /* the longest names */
    if (!(job = create_job())) return;
    lstrcpyW( url, L"http://127.0.0.1/" );
    for (i = lstrlenW( url ); i < 2201; i++) url[i] = 'a';
    url[i] = 0;
    hr = IBackgroundCopyJob_AddFile( job, url, path_of( L"n" ) );
    ok( hr == E_INVALIDARG, "got %#lx\n", hr );
    url[2200] = 0;
    hr = IBackgroundCopyJob_AddFile( job, url, path_of( L"n" ) );
    ok( hr == S_OK, "got %#lx\n", hr );
    finish_job( job );
}

/* what is in the folder from AddFile to Complete */
static void test_temp_file(void)
{
    static const FILETIME old = { 0x12345678, 0x01c00000 };
    WIN32_FILE_ATTRIBUTE_DATA attr;
    WIN32_FIND_DATAW data;
    IBackgroundCopyJob *job;
    BG_JOB_STATE state;
    HANDLE file;
    HRESULT hr;

    write_file( L"source2", "the source" );
    file = CreateFileW( path_of( L"source2" ), GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL );
    SetFileTime( file, NULL, NULL, &old );
    CloseHandle( file );
    write_file( L"target", "old" );

    if (!(job = create_job())) return;
    add_file( job, L"source2", L"target" );
    ok( temp_files( L"", &data, FALSE ) == 1, "got %u temporary files\n", temp_files( L"", NULL, FALSE ) );
    ok( !data.nFileSizeLow, "got size %lu\n", data.nFileSizeLow );
    ok( data.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN, "got attributes %#lx\n", data.dwFileAttributes );
    check_file( L"target", "old" );

    state = run_job( job );
    ok( state == BG_JOB_STATE_TRANSFERRED, "got state %d\n", state );
    ok( temp_files( L"", &data, FALSE ) == 1, "got %u temporary files\n", temp_files( L"", NULL, FALSE ) );
    ok( data.nFileSizeLow == 10, "got size %lu\n", data.nFileSizeLow );
    ok( data.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN, "got attributes %#lx\n", data.dwFileAttributes );
    check_file( L"target", "old" );

    hr = IBackgroundCopyJob_Complete( job );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( !temp_files( L"", NULL, FALSE ), "got temporary files\n" );
    check_file( L"target", "the source" );
    GetFileAttributesExW( path_of( L"target" ), GetFileExInfoStandard, &attr );
    ok( !(attr.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN), "got attributes %#lx\n", attr.dwFileAttributes );
    ok( attr.ftLastWriteTime.dwHighDateTime == old.dwHighDateTime, "got time %#lx\n",
        attr.ftLastWriteTime.dwHighDateTime );

    /* nothing more can be added, and nothing is made for it */
    hr = IBackgroundCopyJob_AddFile( job, path_of( L"source" ), path_of( L"target" ) );
    ok( hr == BG_E_INVALID_STATE, "got %#lx\n", hr );
    ok( !temp_files( L"", NULL, FALSE ), "got temporary files\n" );
    IBackgroundCopyJob_Release( job );
    DeleteFileW( path_of( L"source2" ) );
}

/* one bad file, and none is added */
static void test_file_set(void)
{
    IEnumBackgroundCopyFiles *files;
    IBackgroundCopyJob *job;
    BG_FILE_INFO info[3];
    ULONG count = 1;
    HRESULT hr;

    if (!(job = create_job())) return;
    info[0].RemoteName = info[1].RemoteName = info[2].RemoteName = (WCHAR *)path_of( L"source" );
    info[0].LocalName = (WCHAR *)path_of( L"a" );
    info[1].LocalName = (WCHAR *)L"relative";
    info[2].LocalName = (WCHAR *)path_of( L"c" );
    hr = IBackgroundCopyJob_AddFileSet( job, 3, info );
    ok( hr == E_INVALIDARG, "got %#lx\n", hr );
    ok( !temp_files( L"", NULL, FALSE ), "got temporary files\n" );
    hr = IBackgroundCopyJob_EnumFiles( job, &files );
    ok( hr == S_OK, "got %#lx\n", hr );
    hr = IEnumBackgroundCopyFiles_GetCount( files, &count );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( !count, "got %lu files\n", count );
    IEnumBackgroundCopyFiles_Release( files );
    finish_job( job );
}

/* Complete that fails can be called again */
static void test_complete_again(void)
{
    IBackgroundCopyJob *job;
    BG_JOB_STATE state;
    HANDLE file;
    HRESULT hr;

    /* a target in use */
    write_file( L"target", "old" );
    if (!(job = transferred_job( L"target" ))) return;
    file = CreateFileW( path_of( L"target" ), GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL );
    ok( file != INVALID_HANDLE_VALUE, "got error %lu\n", GetLastError() );
    hr = IBackgroundCopyJob_Complete( job );
    ok( hr == E_ACCESSDENIED, "got %#lx\n", hr );
    ok( get_state( job ) == BG_JOB_STATE_TRANSFERRED, "got state %d\n", get_state( job ) );
    CloseHandle( file );
    check_file( L"target", "old" );
    hr = IBackgroundCopyJob_Complete( job );
    ok( hr == S_OK, "got %#lx\n", hr );
    check_file( L"target", "source" );
    finish_job( job );

    /* a folder with the name of the target */
    DeleteFileW( path_of( L"target" ) );
    if (!(job = transferred_job( L"target" ))) return;
    CreateDirectoryW( path_of( L"target" ), NULL );
    hr = IBackgroundCopyJob_Complete( job );
    ok( hr == E_ACCESSDENIED, "got %#lx\n", hr );
    ok( get_state( job ) == BG_JOB_STATE_TRANSFERRED, "got state %d\n", get_state( job ) );
    RemoveDirectoryW( path_of( L"target" ) );
    hr = IBackgroundCopyJob_Complete( job );
    ok( hr == S_OK, "got %#lx\n", hr );
    check_file( L"target", "source" );
    finish_job( job );

    /* the second of two files fails first */
    write_file( L"target", "old" );
    write_file( L"target2", "old" );
    if (!(job = create_job())) return;
    add_file( job, L"source", L"target" );
    add_file( job, L"source", L"target2" );
    state = run_job( job );
    ok( state == BG_JOB_STATE_TRANSFERRED, "got state %d\n", state );
    file = CreateFileW( path_of( L"target2" ), GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL );
    ok( file != INVALID_HANDLE_VALUE, "got error %lu\n", GetLastError() );
    hr = IBackgroundCopyJob_Complete( job );
    ok( hr == E_ACCESSDENIED, "got %#lx\n", hr );
    CloseHandle( file );
    check_file( L"target2", "old" );
    hr = IBackgroundCopyJob_Complete( job );
    ok( hr == S_OK, "got %#lx\n", hr );
    check_file( L"target", "source" );
    check_file( L"target2", "source" );
    ok( !temp_files( L"", NULL, FALSE ), "got temporary files\n" );
    finish_job( job );
    DeleteFileW( path_of( L"target2" ) );
}

/* a target that is open cannot be added, whatever the other one shares */
static void test_target_in_use(void)
{
    IBackgroundCopyJob *job;
    HANDLE file;
    HRESULT hr;

    write_file( L"target", "old" );
    if (!(job = create_job())) return;
    file = CreateFileW( path_of( L"target" ), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        NULL, OPEN_EXISTING, 0, NULL );
    ok( file != INVALID_HANDLE_VALUE, "got error %lu\n", GetLastError() );
    hr = IBackgroundCopyJob_AddFile( job, path_of( L"source" ), path_of( L"target" ) );
    ok( hr == HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION), "got %#lx\n", hr );
    CloseHandle( file );
    ok( !temp_files( L"", NULL, FALSE ), "got temporary files\n" );
    add_file( job, L"source", L"target" );
    finish_job( job );
    check_file( L"target", "old" );
}

/* the target has the attributes of a local source */
static void test_attributes(void)
{
    static const DWORD attributes[] = { FILE_ATTRIBUTE_READONLY, FILE_ATTRIBUTE_HIDDEN,
                                        FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_SYSTEM };
    IBackgroundCopyJob *job;
    BG_JOB_STATE state;
    unsigned int i;
    DWORD attr, expect;
    HRESULT hr;

    for (i = 0; i < ARRAY_SIZE(attributes); i++)
    {
        winetest_push_context( "%#lx", attributes[i] );
        DeleteFileW( path_of( L"target" ) );
        write_file( L"source2", "the source" );
        SetFileAttributesW( path_of( L"source2" ), attributes[i] );
        expect = GetFileAttributesW( path_of( L"source2" ) ) & 7;
        ok( expect, "got no attributes\n" );
        if (!(job = create_job())) return;
        add_file( job, L"source2", L"target" );
        state = run_job( job );
        ok( state == BG_JOB_STATE_TRANSFERRED, "got state %d\n", state );
        /* for Cancel this is no obstacle, and for Complete neither */
        if (i == 0)
        {
            hr = IBackgroundCopyJob_Cancel( job );
            ok( hr == S_OK, "got %#lx\n", hr );
            IBackgroundCopyJob_Release( job );
            if (!(job = create_job())) return;
            add_file( job, L"source2", L"target" );
            state = run_job( job );
            ok( state == BG_JOB_STATE_TRANSFERRED, "got state %d\n", state );
        }
        hr = IBackgroundCopyJob_Complete( job );
        ok( hr == S_OK, "got %#lx\n", hr );
        ok( !temp_files( L"", NULL, FALSE ), "got temporary files\n" );
        attr = GetFileAttributesW( path_of( L"target" ) );
        ok( (attr & 7) == expect, "got attributes %#lx, expected %#lx\n", attr, expect );
        SetFileAttributesW( path_of( L"target" ), FILE_ATTRIBUTE_NORMAL );
        SetFileAttributesW( path_of( L"source2" ), FILE_ATTRIBUTE_NORMAL );
        check_file( L"target", "the source" );
        finish_job( job );
        winetest_pop_context();
    }
    DeleteFileW( path_of( L"source2" ) );
}

/* a job that is ready goes on by itself when it gets another file */
static void test_add_to_transferred(void)
{
    DWORD start = GetTickCount();
    IBackgroundCopyJob *job;
    BG_JOB_STATE state;
    HRESULT hr;

    if (!(job = transferred_job( L"target" ))) return;
    add_file( job, L"source", L"target2" );
    while ((state = get_state( job )) != BG_JOB_STATE_TRANSFERRED && GetTickCount() - start < 30000) Sleep( 20 );
    ok( state == BG_JOB_STATE_TRANSFERRED, "got state %d\n", state );
    hr = IBackgroundCopyJob_Complete( job );
    ok( hr == S_OK, "got %#lx\n", hr );
    check_file( L"target", "source" );
    check_file( L"target2", "source" );
    ok( !temp_files( L"", NULL, FALSE ), "got temporary files\n" );
    finish_job( job );
    DeleteFileW( path_of( L"target2" ) );
}

/* put a file of somebody else in the place of the only temporary one */
static void swap_temp_file( WCHAR *name )
{
    WIN32_FIND_DATAW data;

    ok( temp_files( L"", &data, FALSE ) == 1, "got no temporary file\n" );
    lstrcpyW( name, data.cFileName );
    write_file( L"other", "of somebody else" );
    ok( DeleteFileW( path_of( name ) ), "got error %lu\n", GetLastError() );
    ok( MoveFileW( path_of( L"other" ), path_of( name ) ), "got error %lu\n", GetLastError() );
}

static BOOL is_foreign( const WCHAR *name )
{
    char buffer[32] = {0};
    DWORD size = 0;
    HANDLE file;

    file = CreateFileW( path_of( name ), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                        OPEN_EXISTING, 0, 0 );
    if (file == INVALID_HANDLE_VALUE) return FALSE;
    ReadFile( file, buffer, sizeof(buffer) - 1, &size, NULL );
    CloseHandle( file );
    return !strcmp( buffer, "of somebody else" );
}

/* somebody changes the folder below the job */
static void test_changes(void)
{
    WCHAR name[MAX_PATH];
    IBackgroundCopyJob *job;
    BG_JOB_STATE state;
    unsigned int i;
    HRESULT hr;

    /* the temporary file is gone before the transfer: there is a new one */
    write_file( L"target", "old" );
    if (!(job = create_job())) return;
    add_file( job, L"source", L"target" );
    ok( temp_files( L"", NULL, TRUE ) == 1, "got no temporary file\n" );
    state = run_job( job );
    ok( state == BG_JOB_STATE_TRANSFERRED, "got state %d\n", state );
    /* gone after it: the target stays */
    ok( temp_files( L"", NULL, TRUE ) == 1, "got no temporary file\n" );
    hr = IBackgroundCopyJob_Complete( job );
    ok( hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND), "got %#lx\n", hr );
    ok( get_state( job ) == BG_JOB_STATE_TRANSFERRED, "got state %d\n", get_state( job ) );
    check_file( L"target", "old" );
    finish_job( job );
    check_file( L"target", "old" );

    /* Another file has the name of the temporary one. Windows goes by the name, writes into that file, deletes it and gives it out
     * as the target; we leave it alone. Before the transfer the job takes another name, and the program sees no difference. */
    for (i = 0; i < 2; i++)
    {
        if (!(job = create_job())) return;
        add_file( job, L"source", L"target" );
        swap_temp_file( name );
        state = run_job( job );
        ok( state == BG_JOB_STATE_TRANSFERRED, "got state %d\n", state );
        ok( is_foreign( name ) || broken( !is_foreign( name ) ), "%s was written to\n", debugstr_w(name) );
        hr = i ? IBackgroundCopyJob_Complete( job ) : IBackgroundCopyJob_Cancel( job );
        ok( hr == S_OK, "%u: got %#lx\n", i, hr );
        check_file( L"target", i ? "source" : "old" );
        ok( is_foreign( name ) || broken( GetFileAttributesW( path_of( name ) ) == INVALID_FILE_ATTRIBUTES ),
            "%s was changed\n", debugstr_w(name) );
        DeleteFileW( path_of( name ) );
        ok( !temp_files( L"", NULL, TRUE ), "got temporary files\n" );
        IBackgroundCopyJob_Release( job );
    }
    write_file( L"target", "old" );

    /* After it the content is gone, and Complete answers as for a temporary file that is missing. */
    if (!(job = transferred_job( L"target" ))) return;
    swap_temp_file( name );
    hr = IBackgroundCopyJob_Complete( job );
    ok( hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) || broken( hr == S_OK ), "got %#lx\n", hr );
    if (hr != S_OK)
    {
        ok( get_state( job ) == BG_JOB_STATE_TRANSFERRED, "got state %d\n", get_state( job ) );
        check_file( L"target", "old" );
        hr = IBackgroundCopyJob_Cancel( job );
        ok( hr == S_OK, "got %#lx\n", hr );
        ok( is_foreign( name ), "%s was changed\n", debugstr_w(name) );
        DeleteFileW( path_of( name ) );
    }
    IBackgroundCopyJob_Release( job );
    write_file( L"target", "old" );

    /* another folder of the same name */
    CreateDirectoryW( path_of( L"sub" ), NULL );
    if (!(job = transferred_job( L"sub\\target" ))) return;
    ok( MoveFileW( path_of( L"sub" ), path_of( L"moved" ) ), "got error %lu\n", GetLastError() );
    CreateDirectoryW( path_of( L"sub" ), NULL );
    write_file( L"sub\\target", "another" );
    hr = IBackgroundCopyJob_Complete( job );
    ok( hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND), "got %#lx\n", hr );
    ok( get_state( job ) == BG_JOB_STATE_TRANSFERRED, "got state %d\n", get_state( job ) );
    check_file( L"sub\\target", "another" );
    /* and the old one again */
    DeleteFileW( path_of( L"sub\\target" ) );
    ok( RemoveDirectoryW( path_of( L"sub" ) ), "got error %lu\n", GetLastError() );
    ok( MoveFileW( path_of( L"moved" ), path_of( L"sub" ) ), "got error %lu\n", GetLastError() );
    hr = IBackgroundCopyJob_Complete( job );
    ok( hr == S_OK, "got %#lx\n", hr );
    check_file( L"sub\\target", "source" );
    ok( !temp_files( L"sub", NULL, FALSE ), "got temporary files\n" );
    finish_job( job );
    DeleteFileW( path_of( L"sub\\target" ) );

    /* no folder at the transfer */
    if (!(job = create_job())) return;
    add_file( job, L"source", L"sub\\target" );
    ok( temp_files( L"sub", NULL, TRUE ) == 1, "got no temporary file\n" );
    ok( RemoveDirectoryW( path_of( L"sub" ) ), "got error %lu\n", GetLastError() );
    state = run_job( job );
    todo_wine ok( state == BG_JOB_STATE_TRANSIENT_ERROR, "got state %d\n", state );
    ok( state != BG_JOB_STATE_TRANSFERRED, "got state %d\n", state );
    hr = IBackgroundCopyJob_Complete( job );
    ok( hr == BG_S_PARTIAL_COMPLETE, "got %#lx\n", hr );
    finish_job( job );
}

START_TEST(local)
{
    WCHAR temp[MAX_PATH];
    HRESULT hr;

    CoInitializeEx( NULL, COINIT_MULTITHREADED );
    hr = CoCreateInstance( &CLSID_BackgroundCopyManager, NULL, CLSCTX_LOCAL_SERVER,
                           &IID_IBackgroundCopyManager, (void **)&manager );
    if (FAILED(hr))
    {
        win_skip( "no BITS service, %#lx\n", hr );
        CoUninitialize();
        return;
    }
    GetTempPathW( ARRAY_SIZE(temp), temp );
    swprintf( dir, ARRAY_SIZE(dir), L"%swinetest-qmgr-%lu", temp, GetCurrentProcessId() );
    ok( CreateDirectoryW( dir, NULL ), "got error %lu\n", GetLastError() );
    write_file( L"source", "source" );

    test_names();
    test_temp_file();
    test_file_set();
    test_complete_again();
    test_changes();
    test_target_in_use();
    test_attributes();
    test_add_to_transferred();

    DeleteFileW( path_of( L"source" ) );
    DeleteFileW( path_of( L"target" ) );
    ok( RemoveDirectoryW( dir ), "something is left in the folder, error %lu\n", GetLastError() );
    IBackgroundCopyManager_Release( manager );
    CoUninitialize();
}
