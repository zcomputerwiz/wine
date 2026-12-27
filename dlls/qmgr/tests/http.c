/*
 * Unit test suite for the answers of an HTTP server to a job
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
#include <winsock2.h>

#define COBJMACROS

#include "wine/test.h"
#include "winhttp.h"
#include "bits.h"
#include "bits5_0.h"

static const char old_content[] = "the file that was there before";
static const char new_content[] = "the file of the server";

static IBackgroundCopyManager *manager;
static WCHAR target[MAX_PATH];
static unsigned short port;
static HANDLE slow_started, slow_release;
static LONG asked;

static void send_answer( SOCKET s, const char *request )
{
    BOOL body = strncmp( request, "HEAD ", 5 ), first = TRUE;
    const char *path = strchr( request, '/' ), *content = new_content;
    char head[256], half[500], late[4096];
    unsigned int i;
    ULONGLONG length;
    const char *extra = "";
    int status = 200;
    BOOL cut = !strncmp( path ? path : "", "/whole-", 7 );

    if (!path) return;
    if (!strncmp( path, "/whole", 6 ) || !strncmp( path, "/part", 5 ))
    {
        if (body) status = 206;
        if (!strncmp( path, "/whole", 6 )) extra = "Content-Range: bytes 0-21/22\r\n";
        if (!strncmp( path, "/part ", 6 )) extra = "Content-Range: bytes 0-21/40\r\n";
    }
    if (!strncmp( path, "/chunked ", 9 ))
    {
        /* the first chunk of two */
        sprintf( head, "HTTP/1.1 200 OK\r\nConnection: close\r\nTransfer-Encoding: chunked\r\n\r\n" );
        send( s, head, strlen( head ), 0 );
        if (!body) return;
        sprintf( head, "%x\r\n%s\r\n", (int)strlen( content ), content );
        send( s, head, strlen( head ), 0 );
        return;
    }
    if (!strncmp( path, "/both", 5 ))
    {
        /* both ways to tell the size, which agree or do not */
        sprintf( head, "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: %d\r\n"
                 "Transfer-Encoding: chunked\r\n\r\n", path[5] == ' ' ? (int)strlen( content ) : 1000 );
        send( s, head, strlen( head ), 0 );
        if (!body) return;
        sprintf( head, "%x\r\n%s\r\n0\r\n\r\n", (int)strlen( content ), content );
        send( s, head, strlen( head ), 0 );
        return;
    }
    if (body && cut)
    {
        /* the range is the whole file, the content is not */
        sprintf( head, "HTTP/1.1 206 Partial\r\nConnection: close\r\n%s%s\r\n%.10s", extra,
                 strncmp( path, "/whole-short ", 13 ) ? "" : "Content-Length: 10\r\n", content );
        send( s, head, strlen( head ), 0 );
        return;
    }
    if (!strncmp( path, "/dated ", 7 )) extra = "Last-Modified: Sat, 03 Feb 2001 04:05:06 GMT\r\n";
    if (!strncmp( path, "/once ", 6 ) && !InterlockedExchange( &asked, 1 )) status = 404;
    if (!strncmp( path, "/status/", 8 ))
    {
        status = atoi( path + 8 );
        content = "an error page";
    }
    length = strlen( content );
    if (!strncmp( path, "/short ", 7 ) || !strncmp( path, "/slow ", 6 )) length = 2 * sizeof(half);
    if (!strncmp( path, "/fast ", 6 )) length = 0x40000000;
    if (!strncmp( path, "/late ", 6 )) length = 200 * sizeof(late);
    if (!strncmp( path, "/huge ", 6 )) length = 5 * (ULONGLONG)0x40000000;

    if (status == 204 || status == 304)
    {
        body = FALSE;
        sprintf( head, "HTTP/1.1 %d Status\r\nConnection: close\r\n\r\n", status );
    }
    else sprintf( head, "HTTP/1.1 %d Status\r\nConnection: close\r\n%sContent-Length: %I64u\r\n\r\n",
                  status, extra, length );
    send( s, head, strlen( head ), 0 );
    if (!body) return;

    if (length == strlen( content ))
    {
        send( s, content, length, 0 );
        return;
    }
    memset( half, 'x', sizeof(half) );
    send( s, half, sizeof(half), 0 );
    if (!strncmp( path, "/late ", 6 ))
    {
        memset( late, 'x', sizeof(late) );
        for (i = 0; i < 200 && send( s, late, sizeof(late) - (i ? 0 : sizeof(half)), 0 ) > 0; i++) Sleep( 1 );
    }
    if (!strncmp( path, "/fast ", 6 ))
    {
        /* always more than the service can take */
        char *data = malloc( 0x100000 );
        memset( data, 'x', 0x100000 );
        while (length && send( s, data, min( length, 0x100000 ) - (first ? sizeof(half) : 0), 0 ) > 0)
        {
            length -= min( length, 0x100000 );
            first = FALSE;
        }
        free( data );
    }
    if (!strncmp( path, "/slow ", 6 ))
    {
        SetEvent( slow_started );
        WaitForSingleObject( slow_release, 20000 );
    }
}

static DWORD CALLBACK connection_thread( void *arg )
{
    SOCKET s = (SOCKET)arg;
    char request[4096];
    int len, ret;

    for (len = 0; len < sizeof(request) - 1; len += ret)
    {
        if ((ret = recv( s, request + len, sizeof(request) - 1 - len, 0 )) <= 0) break;
        request[len + ret] = 0;
        if (strstr( request, "\r\n\r\n" )) break;
    }
    if (len < sizeof(request) - 1 && ret > 0) send_answer( s, request );
    shutdown( s, SD_SEND );
    while (recv( s, request, sizeof(request), 0 ) > 0) /* nothing */;
    closesocket( s );
    return 0;
}

static DWORD CALLBACK server_thread( void *arg )
{
    SOCKET s, server = (SOCKET)arg;

    while ((s = accept( server, NULL, NULL )) != INVALID_SOCKET)
        CloseHandle( CreateThread( NULL, 0, connection_thread, (void *)s, 0, NULL ) );
    return 0;
}

static SOCKET start_server( HANDLE *thread )
{
    struct sockaddr_in addr = { AF_INET };
    int len = sizeof(addr);
    SOCKET s;

    s = socket( AF_INET, SOCK_STREAM, 0 );
    ok( s != INVALID_SOCKET, "socket failed %d\n", WSAGetLastError() );
    addr.sin_addr.s_addr = htonl( INADDR_LOOPBACK );
    ok( !bind( s, (struct sockaddr *)&addr, sizeof(addr) ), "bind failed %d\n", WSAGetLastError() );
    ok( !listen( s, 5 ), "listen failed %d\n", WSAGetLastError() );
    ok( !getsockname( s, (struct sockaddr *)&addr, &len ), "getsockname failed %d\n", WSAGetLastError() );
    port = ntohs( addr.sin_port );
    *thread = CreateThread( NULL, 0, server_thread, (void *)s, 0, NULL );
    return s;
}

static void write_target(void)
{
    HANDLE file;
    DWORD size;
    BOOL ret;

    file = CreateFileW( target, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL );
    ok( file != INVALID_HANDLE_VALUE, "got error %lu\n", GetLastError() );
    ret = WriteFile( file, old_content, strlen( old_content ), &size, NULL );
    ok( ret, "got error %lu\n", GetLastError() );
    CloseHandle( file );
}

#define check_target( content ) check_target_( __LINE__, content )
static void check_target_( int line, const char *content )
{
    char buf[2048];
    DWORD size = 0;
    HANDLE file;

    file = CreateFileW( target, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL );
    ok_(__FILE__, line)( file != INVALID_HANDLE_VALUE, "the target is gone, error %lu\n", GetLastError() );
    if (file == INVALID_HANDLE_VALUE) return;
    ReadFile( file, buf, sizeof(buf) - 1, &size, NULL );
    buf[size] = 0;
    ok_(__FILE__, line)( !strcmp( buf, content ), "got %lu bytes, %s\n", size, debugstr_a( buf ) );
    CloseHandle( file );
}

/* a job for one file, whose target exists already */
static IBackgroundCopyJob *create_job_url( const WCHAR *url )
{
    BITS_JOB_PROPERTY_VALUE value;
    IBackgroundCopyJob5 *job5;
    IBackgroundCopyJob *job;
    HRESULT hr;
    GUID id;

    write_target();
    hr = IBackgroundCopyManager_CreateJob( manager, L"winetest http", BG_JOB_TYPE_DOWNLOAD, &id, &job );
    ok( hr == S_OK, "got %#lx\n", hr );
    if (hr != S_OK) return NULL;

    /* also with a connection that is paid by its use */
    if (SUCCEEDED(IBackgroundCopyJob_QueryInterface( job, &IID_IBackgroundCopyJob5, (void **)&job5 )))
    {
        value.Dword = BITS_COST_STATE_TRANSFER_ALWAYS;
        IBackgroundCopyJob5_SetProperty( job5, BITS_JOB_PROPERTY_ID_COST_FLAGS, value );
        IBackgroundCopyJob5_Release( job5 );
    }
    /* foreground: the job does not wait for others */
    IBackgroundCopyJob_SetPriority( job, BG_JOB_PRIORITY_FOREGROUND );

    hr = IBackgroundCopyJob_AddFile( job, url, target );
    ok( hr == S_OK, "got %#lx\n", hr );
    return job;
}

/* the same for a file of the server */
static IBackgroundCopyJob *create_job( const char *path )
{
    WCHAR url[128];

    swprintf( url, ARRAY_SIZE(url), L"http://127.0.0.1:%u%S", port, path );
    return create_job_url( url );
}

static IBackgroundCopyJob *resume_job( IBackgroundCopyJob *job )
{
    HRESULT hr;

    if (!job) return NULL;
    hr = IBackgroundCopyJob_Resume( job );
    ok( hr == S_OK, "got %#lx\n", hr );
    return job;
}

static IBackgroundCopyJob *start_job( const char *path )
{
    return resume_job( create_job( path ) );
}

static BG_JOB_STATE wait_job( IBackgroundCopyJob *job )
{
    BG_JOB_STATE state = BG_JOB_STATE_QUEUED;
    DWORD start = GetTickCount();

    while (GetTickCount() - start < 30000)
    {
        IBackgroundCopyJob_GetState( job, &state );
        if (state == BG_JOB_STATE_TRANSFERRED || state == BG_JOB_STATE_ERROR ||
            state == BG_JOB_STATE_TRANSIENT_ERROR) break;
        Sleep( 20 );
    }
    return state;
}

static void check_error_context( IBackgroundCopyJob *job, BG_ERROR_CONTEXT expect_context, HRESULT expect )
{
    BG_ERROR_CONTEXT context = 0;
    IBackgroundCopyError *error;
    HRESULT hr, code = S_OK;

    hr = IBackgroundCopyJob_GetError( job, &error );
    ok( hr == S_OK, "got %#lx\n", hr );
    if (hr != S_OK) return;
    hr = IBackgroundCopyError_GetError( error, &context, &code );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( context == expect_context, "got context %d\n", context );
    ok( code == expect, "got code %#lx, expected %#lx\n", code, expect );
    IBackgroundCopyError_Release( error );
}

static void check_error( IBackgroundCopyJob *job, HRESULT expect )
{
    check_error_context( job, BG_ERROR_CONTEXT_REMOTE_FILE, expect );
}

static void test_success( const char *path )
{
    IBackgroundCopyJob *job;
    BG_JOB_STATE state;
    HRESULT hr;

    if (!(job = start_job( path ))) return;
    state = wait_job( job );
    ok( state == BG_JOB_STATE_TRANSFERRED, "got state %d\n", state );
    check_target( old_content );
    hr = IBackgroundCopyJob_Complete( job );
    ok( hr == S_OK, "got %#lx\n", hr );
    check_target( new_content );
    IBackgroundCopyJob_Release( job );
}

/* a job whose server says no never counts as transferred, and never touches the target */
static void test_status(void)
{
    static const struct
    {
        int status;
        BOOL transient;
    }
    tests[] =
    {
        { 201, TRUE }, { 204, TRUE }, { 304, TRUE }, { 400 }, { 403 }, { 404 }, { 405 }, { 408, TRUE },
        { 409, TRUE }, { 410 }, { 429 }, { 500, TRUE }, { 501, TRUE }, { 502, TRUE }, { 503, TRUE }, { 599, TRUE },
    };
    IBackgroundCopyJob *job;
    BG_JOB_STATE state;
    unsigned int i;
    char path[32];
    HRESULT hr;

    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        winetest_push_context( "%d", tests[i].status );
        sprintf( path, "/status/%d", tests[i].status );
        if ((job = start_job( path )))
        {
            state = wait_job( job );
            ok( state == BG_JOB_STATE_ERROR || state == BG_JOB_STATE_TRANSIENT_ERROR, "got state %d\n", state );
            todo_wine_if( tests[i].transient )
            ok( state == (tests[i].transient ? BG_JOB_STATE_TRANSIENT_ERROR : BG_JOB_STATE_ERROR),
                "got state %d\n", state );
            check_error( job, MAKE_HRESULT( SEVERITY_ERROR, FACILITY_HTTP, tests[i].status ) );
            hr = IBackgroundCopyJob_Complete( job );
            ok( hr == BG_S_PARTIAL_COMPLETE, "got %#lx\n", hr );
            check_target( old_content );
            IBackgroundCopyJob_Release( job );
        }
        winetest_pop_context();
    }
}

/* a part of the file that nobody asked for is not the file */
static void test_partial( const char *path, HRESULT expect, BOOL transient )
{
    IBackgroundCopyJob *job;
    BG_JOB_STATE state;
    HRESULT hr;

    winetest_push_context( "%s", path );
    if ((job = start_job( path )))
    {
        state = wait_job( job );
        todo_wine_if( transient )
        ok( state == (transient ? BG_JOB_STATE_TRANSIENT_ERROR : BG_JOB_STATE_ERROR), "got state %d\n", state );
        check_error( job, expect );
        hr = IBackgroundCopyJob_Complete( job );
        ok( hr == BG_S_PARTIAL_COMPLETE, "got %#lx\n", hr );
        check_target( old_content );
        IBackgroundCopyJob_Release( job );
    }
    winetest_pop_context();
}

/* a chunked answer without its end; Windows wants the size of a file, and has an error before that */
static void test_chunked(void)
{
    IBackgroundCopyJob *job;
    BG_JOB_STATE state;

    if (!(job = start_job( "/chunked" ))) return;
    state = wait_job( job );
    ok( state == BG_JOB_STATE_ERROR, "got state %d\n", state );
    IBackgroundCopyJob_Complete( job );
    check_target( old_content );
    IBackgroundCopyJob_Release( job );
}

/* a connection that ends before the announced size; Windows gets a file of more than 2 GB by ranges only,
 * and has another error for a server without them */
static void test_short( const char *path, ULONGLONG size )
{
    IEnumBackgroundCopyFiles *files;
    BG_FILE_PROGRESS progress;
    BG_JOB_PROGRESS total;
    IBackgroundCopyFile *file;
    IBackgroundCopyJob *job;
    BG_JOB_STATE state;
    HRESULT hr;

    winetest_push_context( "%s", path );
    if ((job = start_job( path )))
    {
        state = wait_job( job );
        ok( state == BG_JOB_STATE_ERROR || state == BG_JOB_STATE_TRANSIENT_ERROR, "got state %d\n", state );
        if (size < 0x80000000)
        {
            todo_wine ok( state == BG_JOB_STATE_TRANSIENT_ERROR, "got state %d\n", state );
            check_error( job, BG_E_CONNECTION_CLOSED );
        }

        hr = IBackgroundCopyJob_EnumFiles( job, &files );
        ok( hr == S_OK, "got %#lx\n", hr );
        hr = IEnumBackgroundCopyFiles_Next( files, 1, &file, NULL );
        ok( hr == S_OK, "got %#lx\n", hr );
        hr = IBackgroundCopyFile_GetProgress( file, &progress );
        ok( hr == S_OK, "got %#lx\n", hr );
        ok( progress.BytesTotal == size, "got size %I64u\n", progress.BytesTotal );
        ok( progress.BytesTransferred <= 500, "got %I64u bytes\n", progress.BytesTransferred );
        ok( !progress.Completed, "the file is completed\n" );
        IBackgroundCopyFile_Release( file );
        IEnumBackgroundCopyFiles_Release( files );

        /* the bytes of the first attempt are not counted again */
        hr = IBackgroundCopyJob_Resume( job );
        ok( hr == S_OK, "got %#lx\n", hr );
        wait_job( job );
        hr = IBackgroundCopyJob_GetProgress( job, &total );
        ok( hr == S_OK, "got %#lx\n", hr );
        ok( total.BytesTransferred <= 500, "got %I64u bytes\n", total.BytesTransferred );
        ok( !total.FilesTransferred, "got %lu files\n", total.FilesTransferred );

        hr = IBackgroundCopyJob_Complete( job );
        ok( hr == BG_S_PARTIAL_COMPLETE, "got %#lx\n", hr );
        check_target( old_content );
        IBackgroundCopyJob_Release( job );
    }
    winetest_pop_context();
}

static void test_cancel(void)
{
    IBackgroundCopyJob *job;
    BG_JOB_STATE state;
    HRESULT hr;
    DWORD ret;

    /* in the middle of the transfer */
    if (!(job = start_job( "/slow" ))) return;
    ret = WaitForSingleObject( slow_started, 30000 );
    ok( !ret, "the transfer did not start\n" );
    hr = IBackgroundCopyJob_Cancel( job );
    ok( hr == S_OK, "got %#lx\n", hr );
    SetEvent( slow_release );
    check_target( old_content );
    IBackgroundCopyJob_Release( job );

    /* after it */
    if (!(job = start_job( "/file" ))) return;
    state = wait_job( job );
    ok( state == BG_JOB_STATE_TRANSFERRED, "got state %d\n", state );
    hr = IBackgroundCopyJob_Cancel( job );
    ok( hr == S_OK, "got %#lx\n", hr );
    check_target( old_content );
    IBackgroundCopyJob_Release( job );
}

/* Content still arrives when the job is cancelled and the next one begins: the service must not take it into memory that is in use
 * for something else by then. */
static void test_cancel_late(void)
{
    IBackgroundCopyJob *job, *next;
    BG_JOB_STATE state;
    unsigned int i;
    DWORD start;
    HRESULT hr;

    if (!(job = start_job( "/late" ))) return;
    for (i = 0; i < 100; i++)
    {
        winetest_push_context( "%u", i );
        if (!(next = start_job( "/late" ))) return;
        start = GetTickCount();
        do hr = IBackgroundCopyJob_GetState( job, &state );
        while (hr == S_OK && state != BG_JOB_STATE_TRANSFERRING && GetTickCount() - start < 1000);
        ok( hr == S_OK, "got %#lx\n", hr );
        Sleep( i % 5 );
        hr = IBackgroundCopyJob_Cancel( job );
        ok( hr == S_OK, "got %#lx\n", hr );
        IBackgroundCopyJob_Release( job );
        job = next;
        winetest_pop_context();
        if (hr != S_OK) break;
    }
    hr = IBackgroundCopyJob_Cancel( job );
    ok( hr == S_OK, "got %#lx\n", hr );
    IBackgroundCopyJob_Release( job );
    check_target( old_content );
}

/* A server that sends without a pause: Cancel does not wait for the whole file. */
static void test_cancel_fast(void)
{
    IBackgroundCopyJob *job;
    BG_JOB_STATE state;
    DWORD start;
    unsigned int i;
    HRESULT hr;

    for (i = 0; i < 3; i++)
    {
        winetest_push_context( "%u", i );
        if (!(job = start_job( "/fast" ))) return;
        start = GetTickCount();
        do hr = IBackgroundCopyJob_GetState( job, &state );
        while (hr == S_OK && state != BG_JOB_STATE_TRANSFERRING && GetTickCount() - start < 5000);
        ok( state == BG_JOB_STATE_TRANSFERRING, "got state %d\n", state );
        Sleep( 100 );
        start = GetTickCount();
        hr = IBackgroundCopyJob_Cancel( job );
        start = GetTickCount() - start;
        ok( hr == S_OK, "got %#lx\n", hr );
        ok( start < 1500, "Cancel took %lu ms\n", start );
        check_target( old_content );
        IBackgroundCopyJob_Release( job );
        winetest_pop_context();
    }
}

struct finish_params
{
    IBackgroundCopyJob *job;
    BOOL                complete;
    HRESULT             hr;
};

static DWORD CALLBACK finish_thread( void *arg )
{
    struct finish_params *params = arg;

    CoInitializeEx( NULL, COINIT_MULTITHREADED );
    params->hr = params->complete ? IBackgroundCopyJob_Complete( params->job ) : IBackgroundCopyJob_Cancel( params->job );
    CoUninitialize();
    return 0;
}

/* Cancel and Complete at the same moment, during a transfer: only one of them finishes the job */
static void test_cancel_complete(void)
{
    struct finish_params params[2];
    HANDLE threads[2];
    BG_JOB_STATE state;
    unsigned int i, j;
    HRESULT hr;
    DWORD ret;

    for (i = 0; i < 30; i++)
    {
        winetest_push_context( "%u", i );
        if (!(params[0].job = start_job( "/late" ))) return;
        params[1].job = params[0].job;
        Sleep( 20 + i % 7 );
        for (j = 0; j < 2; j++)
        {
            params[j].complete = (i + j) % 2;
            threads[j] = CreateThread( NULL, 0, finish_thread, &params[j], 0, NULL );
        }
        ret = WaitForMultipleObjects( 2, threads, TRUE, 20000 );
        ok( !ret, "got %lu\n", ret );
        if (params[0].complete)
        {
            struct finish_params tmp = params[0];
            params[0] = params[1];
            params[1] = tmp;
        }
        /* 0 is Cancel now */
        hr = IBackgroundCopyJob_GetState( params[0].job, &state );
        ok( hr == S_OK, "got %#lx\n", hr );
        ok( (params[0].hr == S_OK && params[1].hr == BG_E_INVALID_STATE && state == BG_JOB_STATE_CANCELLED) ||
            (params[0].hr == BG_E_INVALID_STATE && SUCCEEDED(params[1].hr) && state == BG_JOB_STATE_ACKNOWLEDGED),
            "Cancel %#lx, Complete %#lx, state %d\n", params[0].hr, params[1].hr, state );
        CloseHandle( threads[0] );
        CloseHandle( threads[1] );
        IBackgroundCopyJob_Release( params[0].job );
        winetest_pop_context();
    }
}

/* the size of the only temporary file beside the target, or -1 */
static LONGLONG temp_size(void)
{
    WIN32_FIND_DATAW data;
    WCHAR name[MAX_PATH];
    unsigned int count = 0;
    HANDLE find;

    lstrcpyW( name, target );
    lstrcpyW( wcsrchr( name, '\\' ) + 1, L"BIT*.tmp" );
    find = FindFirstFileW( name, &data );
    if (find == INVALID_HANDLE_VALUE) return -1;
    do count++; while (FindNextFileW( find, &data ));
    FindClose( find );
    ok( count == 1, "got %u temporary files\n", count );
    return ((LONGLONG)data.nFileSizeHigh << 32) | data.nFileSizeLow;
}

static void test_temp_file(void)
{
    WIN32_FILE_ATTRIBUTE_DATA attr;
    IBackgroundCopyJob *job;
    BG_JOB_STATE state;
    SYSTEMTIME time;
    unsigned int i;
    HRESULT hr;
    DWORD ret;

    /* the target gets the time that the server tells */
    if (!(job = start_job( "/dated" ))) return;
    ok( temp_size() >= 0, "no temporary file\n" );
    state = wait_job( job );
    ok( state == BG_JOB_STATE_TRANSFERRED, "got state %d\n", state );
    ok( temp_size() == strlen( new_content ), "got size %I64d\n", temp_size() );
    hr = IBackgroundCopyJob_Complete( job );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( temp_size() == -1, "a temporary file is left\n" );
    check_target( new_content );
    ret = GetFileAttributesExW( target, GetFileExInfoStandard, &attr );
    ok( ret, "got error %lu\n", GetLastError() );
    FileTimeToSystemTime( &attr.ftLastWriteTime, &time );
    ok( time.wYear == 2001 && time.wMonth == 2 && time.wDay == 3 && time.wHour == 4 && time.wMinute == 5 &&
        time.wSecond == 6, "got %u-%u-%u %u:%u:%u\n", time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute,
        time.wSecond );
    IBackgroundCopyJob_Release( job );

    /* the whole size in the middle of the transfer, and Complete then */
    if (!(job = start_job( "/slow" ))) return;
    ret = WaitForSingleObject( slow_started, 30000 );
    ok( !ret, "the transfer did not start\n" );
    for (i = 0; i < 200 && temp_size() != 1000; i++) Sleep( 20 );
    ok( temp_size() == 1000, "got size %I64d\n", temp_size() );
    hr = IBackgroundCopyJob_Complete( job );
    ok( hr == BG_S_PARTIAL_COMPLETE, "got %#lx\n", hr );
    SetEvent( slow_release );
    hr = IBackgroundCopyJob_GetState( job, &state );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( state == BG_JOB_STATE_ACKNOWLEDGED, "got state %d\n", state );
    ok( temp_size() == -1, "a temporary file is left\n" );
    check_target( old_content );
    IBackgroundCopyJob_Release( job );

    /* after an error it stays for the next attempt, until the job is cancelled */
    if (!(job = start_job( "/status/404" ))) return;
    state = wait_job( job );
    ok( state == BG_JOB_STATE_ERROR, "got state %d\n", state );
    ok( temp_size() >= 0, "no temporary file\n" );
    hr = IBackgroundCopyJob_Cancel( job );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( temp_size() == -1, "a temporary file is left\n" );
    check_target( old_content );
    IBackgroundCopyJob_Release( job );
}

/* every failure can be asked for: a source that is not there, and a server that is not there */
static void test_other_errors(void)
{
    struct sockaddr_in addr = { AF_INET };
    int len = sizeof(addr);
    IBackgroundCopyJob *job;
    unsigned short old = port;
    WCHAR source[MAX_PATH];
    BG_JOB_STATE state;
    SOCKET s;

    lstrcpyW( source, target );
    lstrcatW( source, L".missing" );
    if ((job = resume_job( create_job_url( source ) )))
    {
        state = wait_job( job );
        todo_wine ok( state == BG_JOB_STATE_TRANSIENT_ERROR, "got state %d\n", state );
        check_error_context( job, BG_ERROR_CONTEXT_LOCAL_FILE, HRESULT_FROM_WIN32( ERROR_FILE_NOT_FOUND ) );
        IBackgroundCopyJob_Cancel( job );
        check_target( old_content );
        IBackgroundCopyJob_Release( job );
    }

    /* bound and not listening: nobody else has the port */
    s = socket( AF_INET, SOCK_STREAM, 0 );
    addr.sin_addr.s_addr = htonl( INADDR_LOOPBACK );
    ok( !bind( s, (struct sockaddr *)&addr, sizeof(addr) ), "bind failed %d\n", WSAGetLastError() );
    getsockname( s, (struct sockaddr *)&addr, &len );
    port = ntohs( addr.sin_port );
    if ((job = start_job( "/file" )))
    {
        state = wait_job( job );
        todo_wine ok( state == BG_JOB_STATE_TRANSIENT_ERROR, "got state %d\n", state );
        check_error( job, HRESULT_FROM_WIN32( ERROR_WINHTTP_CANNOT_CONNECT ) );
        IBackgroundCopyJob_Cancel( job );
        check_target( old_content );
        IBackgroundCopyJob_Release( job );
    }
    port = old;
    closesocket( s );
}

enum action { ACTION_NONE, ACTION_CANCEL, ACTION_COMPLETE, ACTION_RESUME };

struct callback
{
    IBackgroundCopyCallback IBackgroundCopyCallback_iface;
    LONG ref;
    enum action action;
    HANDLE done;
    LONG errors, transferred;
    HRESULT hr, code;
    BG_ERROR_CONTEXT context;
    BG_JOB_STATE state;
    GUID id;
};

static struct callback *impl_from_IBackgroundCopyCallback( IBackgroundCopyCallback *iface )
{
    return CONTAINING_RECORD( iface, struct callback, IBackgroundCopyCallback_iface );
}

static HRESULT WINAPI callback_QueryInterface( IBackgroundCopyCallback *iface, REFIID iid, void **obj )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IBackgroundCopyCallback ))
    {
        IBackgroundCopyCallback_AddRef( iface );
        *obj = iface;
        return S_OK;
    }
    *obj = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI callback_AddRef( IBackgroundCopyCallback *iface )
{
    return InterlockedIncrement( &impl_from_IBackgroundCopyCallback( iface )->ref );
}

static ULONG WINAPI callback_Release( IBackgroundCopyCallback *iface )
{
    struct callback *callback = impl_from_IBackgroundCopyCallback( iface );
    ULONG ref = InterlockedDecrement( &callback->ref );

    if (!ref)
    {
        CloseHandle( callback->done );
        free( callback );
    }
    return ref;
}

static HRESULT WINAPI callback_JobTransferred( IBackgroundCopyCallback *iface, IBackgroundCopyJob *job )
{
    struct callback *callback = impl_from_IBackgroundCopyCallback( iface );

    InterlockedIncrement( &callback->transferred );
    SetEvent( callback->done );
    return S_OK;
}

static HRESULT WINAPI callback_JobError( IBackgroundCopyCallback *iface, IBackgroundCopyJob *job,
                                         IBackgroundCopyError *error )
{
    struct callback *callback = impl_from_IBackgroundCopyCallback( iface );

    IBackgroundCopyJob_GetId( job, &callback->id );
    IBackgroundCopyJob_GetState( job, &callback->state );
    IBackgroundCopyError_GetError( error, &callback->context, &callback->code );
    if (callback->action == ACTION_CANCEL) callback->hr = IBackgroundCopyJob_Cancel( job );
    if (callback->action == ACTION_COMPLETE) callback->hr = IBackgroundCopyJob_Complete( job );
    if (callback->action == ACTION_RESUME) callback->hr = IBackgroundCopyJob_Resume( job );
    InterlockedIncrement( &callback->errors );
    SetEvent( callback->done );
    return S_OK;
}

static HRESULT WINAPI callback_JobModification( IBackgroundCopyCallback *iface, IBackgroundCopyJob *job, DWORD reserved )
{
    return S_OK;
}

static const IBackgroundCopyCallbackVtbl callback_vtbl =
{
    callback_QueryInterface,
    callback_AddRef,
    callback_Release,
    callback_JobTransferred,
    callback_JobError,
    callback_JobModification
};

/* the service may keep its reference for a while after the job */
static struct callback *create_callback( enum action action )
{
    struct callback *callback = calloc( 1, sizeof(*callback) );

    callback->IBackgroundCopyCallback_iface.lpVtbl = &callback_vtbl;
    callback->ref = 1;
    callback->action = action;
    callback->done = CreateEventW( NULL, FALSE, FALSE, NULL );
    return callback;
}

static void test_callback( const char *path, ULONG flags, enum action action, LONG errors, LONG transferred )
{
    struct callback *callback = create_callback( action );
    IBackgroundCopyJob *job;
    BG_JOB_STATE state;
    HRESULT hr;
    DWORD ret;
    GUID id;

    winetest_push_context( "%s flags %lx action %d", path, flags, action );
    if ((job = create_job( path )))
    {
        hr = IBackgroundCopyJob_GetId( job, &id );
        ok( hr == S_OK, "got %#lx\n", hr );
        hr = IBackgroundCopyJob_SetNotifyFlags( job, flags );
        ok( hr == S_OK, "got %#lx\n", hr );
        hr = IBackgroundCopyJob_SetNotifyInterface( job, (IUnknown *)&callback->IBackgroundCopyCallback_iface );
        ok( hr == S_OK, "got %#lx\n", hr );
        hr = IBackgroundCopyJob_Resume( job );
        ok( hr == S_OK, "got %#lx\n", hr );

        if (errors || transferred)
        {
            ret = WaitForSingleObject( callback->done, 30000 );
            ok( !ret, "the callback was not called\n" );
        }
        if (errors && transferred)
        {
            ret = WaitForSingleObject( callback->done, 30000 );
            ok( !ret, "the callback was not called again\n" );
        }
        if (!errors && !transferred)
        {
            state = wait_job( job );
            ok( state == BG_JOB_STATE_ERROR || state == BG_JOB_STATE_TRANSFERRED, "got state %d\n", state );
        }
        Sleep( 300 ); /* for a call too many */
        ok( callback->errors == errors, "got %ld calls of JobError\n", callback->errors );
        ok( callback->transferred == transferred, "got %ld calls of JobTransferred\n", callback->transferred );

        if (callback->errors)
        {
            ok( IsEqualGUID( &callback->id, &id ), "got another job\n" );
            ok( callback->state == BG_JOB_STATE_ERROR, "got state %d\n", callback->state );
            ok( callback->context == BG_ERROR_CONTEXT_REMOTE_FILE, "got context %d\n", callback->context );
            ok( callback->code == BG_E_HTTP_ERROR_404, "got code %#lx\n", callback->code );

            hr = IBackgroundCopyJob_GetState( job, &state );
            ok( hr == S_OK, "got %#lx\n", hr );
            switch (action)
            {
            case ACTION_NONE:
                ok( state == BG_JOB_STATE_ERROR, "got state %d\n", state );
                break;
            case ACTION_CANCEL:
                ok( callback->hr == S_OK, "got %#lx\n", callback->hr );
                ok( state == BG_JOB_STATE_CANCELLED, "got state %d\n", state );
                break;
            case ACTION_COMPLETE:
                ok( callback->hr == BG_S_PARTIAL_COMPLETE, "got %#lx\n", callback->hr );
                ok( state == BG_JOB_STATE_ACKNOWLEDGED, "got state %d\n", state );
                break;
            case ACTION_RESUME:
                ok( callback->hr == S_OK, "got %#lx\n", callback->hr );
                ok( state == BG_JOB_STATE_TRANSFERRED, "got state %d\n", state );
                break;
            }
        }
        IBackgroundCopyJob_Cancel( job );
        check_target( old_content );
        IBackgroundCopyJob_Release( job );
    }
    IBackgroundCopyCallback_Release( &callback->IBackgroundCopyCallback_iface );
    winetest_pop_context();
}

/* a job that is cancelled in the middle calls nobody */
static void test_callback_cancelled(void)
{
    struct callback *callback = create_callback( ACTION_NONE );
    IBackgroundCopyJob *job;
    HRESULT hr;
    DWORD ret;

    if (!(job = create_job( "/slow" )))
    {
        IBackgroundCopyCallback_Release( &callback->IBackgroundCopyCallback_iface );
        return;
    }
    hr = IBackgroundCopyJob_SetNotifyInterface( job, (IUnknown *)&callback->IBackgroundCopyCallback_iface );
    ok( hr == S_OK, "got %#lx\n", hr );
    resume_job( job );
    ret = WaitForSingleObject( slow_started, 30000 );
    ok( !ret, "the transfer did not start\n" );
    hr = IBackgroundCopyJob_Cancel( job );
    ok( hr == S_OK, "got %#lx\n", hr );
    SetEvent( slow_release );
    ret = WaitForSingleObject( callback->done, 500 );
    ok( ret == WAIT_TIMEOUT, "got %lu\n", ret );
    ok( !callback->errors, "got %ld calls of JobError\n", callback->errors );
    ok( !callback->transferred, "got %ld calls of JobTransferred\n", callback->transferred );
    IBackgroundCopyJob_Release( job );
    IBackgroundCopyCallback_Release( &callback->IBackgroundCopyCallback_iface );
}

START_TEST(http)
{
    WCHAR dir[MAX_PATH];
    HANDLE thread;
    WSADATA data;
    SOCKET server;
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
    WSAStartup( MAKEWORD(2, 2), &data );
    slow_started = CreateEventW( NULL, FALSE, FALSE, NULL );
    slow_release = CreateEventW( NULL, FALSE, FALSE, NULL );
    GetTempPathW( ARRAY_SIZE(dir), dir );
    swprintf( target, ARRAY_SIZE(target), L"%swinetest-qmh-%lu", dir, GetCurrentProcessId() );
    lstrcpyW( dir, target );
    ok( CreateDirectoryW( dir, NULL ), "got error %lu\n", GetLastError() );
    lstrcatW( target, L"\\target" );
    server = start_server( &thread );

    test_success( "/file" );
    test_success( "/whole" );
    test_success( "/both" );
    test_cancel();
    test_cancel_late();
    test_cancel_fast();
    test_cancel_complete();
    test_temp_file();
    test_status();
    test_partial( "/part", BG_E_INVALID_SERVER_RESPONSE, FALSE );
    test_partial( "/part-unnamed", BG_E_INSUFFICIENT_RANGE_SUPPORT, FALSE );
    test_partial( "/whole-cut", BG_E_CONNECTION_CLOSED, TRUE );
    test_partial( "/whole-short", BG_E_CONNECTION_CLOSED, TRUE );
    test_partial( "/both-wrong", BG_E_CONNECTION_CLOSED, TRUE );
    test_short( "/short", 1000 );
    test_short( "/huge", 5 * (ULONGLONG)0x40000000 );
    test_chunked();
    test_other_errors();

    test_callback( "/status/404", BG_NOTIFY_JOB_ERROR | BG_NOTIFY_JOB_TRANSFERRED, ACTION_NONE, 1, 0 );
    test_callback( "/status/404", BG_NOTIFY_JOB_ERROR, ACTION_CANCEL, 1, 0 );
    test_callback( "/status/404", BG_NOTIFY_JOB_ERROR, ACTION_COMPLETE, 1, 0 );
    test_callback( "/once", BG_NOTIFY_JOB_ERROR | BG_NOTIFY_JOB_TRANSFERRED, ACTION_RESUME, 1, 1 );
    test_callback_cancelled();
    test_callback( "/status/404", BG_NOTIFY_JOB_TRANSFERRED, ACTION_NONE, 0, 0 );
    test_callback( "/status/404", BG_NOTIFY_JOB_ERROR | BG_NOTIFY_DISABLE, ACTION_NONE, 0, 0 );
    /* the service still works, and calls for a success what was asked for */
    test_callback( "/file", BG_NOTIFY_JOB_ERROR | BG_NOTIFY_JOB_TRANSFERRED, ACTION_NONE, 0, 1 );
    test_callback( "/file", BG_NOTIFY_JOB_ERROR, ACTION_NONE, 0, 0 );
    test_callback( "/file", BG_NOTIFY_JOB_TRANSFERRED | BG_NOTIFY_DISABLE, ACTION_NONE, 0, 0 );

    closesocket( server );
    WaitForSingleObject( thread, 30000 );
    CloseHandle( thread );
    DeleteFileW( target );
    ok( RemoveDirectoryW( dir ), "something is left in the folder, error %lu\n", GetLastError() );
    CloseHandle( slow_started );
    CloseHandle( slow_release );
    IBackgroundCopyManager_Release( manager );
    WSACleanup();
    CoUninitialize();
}
