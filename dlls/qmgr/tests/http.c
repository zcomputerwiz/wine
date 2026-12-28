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
#include "winsvc.h"
#include "bits.h"
#include "bits5_0.h"

static const char old_content[] = "the file that was there before";
static const char new_content[] = "the file of the server";

static IBackgroundCopyManager *manager;
static WCHAR target[MAX_PATH];
static unsigned short port;
static HANDLE slow_started, slow_release;
static LONG asked;

/* what the server for test_continue does */
enum server_mode
{
    MODE_RANGES,        /* everything that is needed */
    MODE_NO_DATE,       /* no Last-Modified */
    MODE_NO_RANGES,     /* always the whole file */
    MODE_WRONG_RANGE,   /* another range than the one that was asked for */
    MODE_NO_RANGE_NAME, /* does not tell which range it is */
    MODE_CHANGED,       /* another file the second time, and says so */
    MODE_CHANGED_SHORT, /* another file that ends before the range */
    MODE_CHANGED_SILENT,/* another file, whose time is all that tells it */
    MODE_ALWAYS_CHANGED,
    MODE_BROKEN,        /* knows the size, and cannot send the file */
};

static enum server_mode server_mode;
static BOOL server_waits;
static LONG head_count, get_count;

/* more than either service reads at once */
#define CONTINUE_SIZE   300000
#define CONTINUE_FIRST  100000
static char last_range[64], last_condition[64], last_auth[64];

static void get_header( const char *request, const char *name, char *buf, size_t size )
{
    const char *value = strstr( request, name ), *end;

    buf[0] = 0;
    if (!value) return;
    value += strlen( name );
    end = strstr( value, "\r\n" );
    if (end - value < size) lstrcpynA( buf, value, end - value + 1 );
}

static void get_continue_content( char *buf, unsigned int size, BOOL changed )
{
    unsigned int i;

    for (i = 0; i < size; i++) buf[i] = (changed ? 'A' : 'a') + i % 26;
    buf[size] = 0;
}

/* A file that may be another one the second time. The first answer ends after a third. */
static void send_continue_answer( SOCKET s, BOOL body )
{
    static const char old_date[] = "Sat, 03 Feb 2001 04:05:06 GMT", new_date[] = "Sun, 04 Feb 2001 04:05:06 GMT";
    unsigned int first = 0, last, size = CONTINUE_SIZE, len;
    static char content[CONTINUE_SIZE + 1];
    BOOL changed = FALSE, again;
    char head[512];
    const char *date;

    again = body ? InterlockedIncrement( &get_count ) > 1 : get_count > 0;
    if (!body) InterlockedIncrement( &head_count );

    if (again && (server_mode == MODE_CHANGED || server_mode == MODE_CHANGED_SHORT || server_mode == MODE_CHANGED_SILENT))
        changed = TRUE;
    date = changed ? new_date : old_date;
    if (changed) size = server_mode == MODE_CHANGED_SHORT ? 900 : 200000;
    if (server_mode == MODE_CHANGED_SILENT) size = CONTINUE_SIZE;
    get_continue_content( content, size, changed );

    if (body && server_mode == MODE_BROKEN)
    {
        sprintf( head, "HTTP/1.1 500 Error\r\nConnection: close\r\nContent-Length: 0\r\n\r\n" );
        send( s, head, strlen( head ), 0 );
        return;
    }
    if (body && ((server_mode == MODE_CHANGED && !strcmp( last_condition, old_date ) && changed) ||
                 server_mode == MODE_ALWAYS_CHANGED))
    {
        sprintf( head, "HTTP/1.1 412 Changed\r\nConnection: close\r\nContent-Length: 0\r\n\r\n" );
        send( s, head, strlen( head ), 0 );
        return;
    }

    last = size - 1;
    len = sprintf( head, "HTTP/1.1 200 OK\r\nConnection: close\r\n" );
    if (body && last_range[0] && server_mode != MODE_NO_RANGES)
    {
        sscanf( last_range, "bytes=%u-%u", &first, &last );
        if (first >= size)
        {
            sprintf( head, "HTTP/1.1 416 Range\r\nConnection: close\r\nContent-Length: 0\r\n\r\n" );
            send( s, head, strlen( head ), 0 );
            return;
        }
        if (last >= size) last = size - 1;
        if (server_mode == MODE_WRONG_RANGE) first -= 100;
        len = sprintf( head, "HTTP/1.1 206 Partial\r\nConnection: close\r\n" );
        if (server_mode != MODE_NO_RANGE_NAME)
            len += sprintf( head + len, "Content-Range: bytes %u-%u/%u\r\n", first, last, size );
    }
    if (server_mode != MODE_NO_DATE) len += sprintf( head + len, "Last-Modified: %s\r\n", date );
    if (server_mode != MODE_NO_RANGES) len += sprintf( head + len, "Accept-Ranges: bytes\r\n" );
    sprintf( head + len, "Content-Length: %u\r\n\r\n", last + 1 - first );
    send( s, head, strlen( head ), 0 );
    if (!body) return;
    if (again)
    {
        send( s, content + first, last + 1 - first, 0 );
        return;
    }
    send( s, content, CONTINUE_FIRST, 0 );
    SetEvent( slow_started );
    if (server_waits) WaitForSingleObject( slow_release, 20000 );
}

/* what test_changing_options gives to the job, always one of the two and always whole */
static LONG changing_requests, changing_wrong;

static void check_changing_headers( const char *request )
{
    char value[2000], auth[64];

    get_header( request, "\r\nX-Winetest: ", value, sizeof(value) );
    InterlockedIncrement( &changing_requests );
    if (!(strlen( value ) == 1500 && strspn( value, "a" ) == 1500) && !(strlen( value ) == 20 && strspn( value, "b" ) == 20))
        InterlockedIncrement( &changing_wrong );
    get_header( request, "\r\nAuthorization: ", auth, sizeof(auth) );
    if (auth[0]) InterlockedIncrement( &changing_wrong ); /* nobody asked for them */
}

/* the requests for /credentials/ and what came with them; the rest of the path are the steps: "auth" wants user:secret,
 * "both" the same and offers Digest too, "other" and "same" are redirects to another or the same server */
static char credentials_requests[16][64];
static LONG credentials_count;

static void send_credentials_answer( SOCKET s, const char *request, const char *path )
{
    char host[64], auth[512], answer[512]; /* Digest is long */
    unsigned int len = strcspn( path, " " );
    const char *other;
    BOOL good, both = !strncmp( path, "/both", 5 );
    LONG i;

    get_header( request, "\r\nHost: ", host, sizeof(host) );
    get_header( request, "\r\nAuthorization: ", auth, sizeof(auth) );
    good = !strcmp( auth, "Basic dXNlcjpzZWNyZXQ=" ) || (both && !strncmp( auth, "Digest username=\"user\"", 22 ));
    i = InterlockedIncrement( &credentials_count ) - 1;
    if (i < ARRAY_SIZE(credentials_requests))
        sprintf( credentials_requests[i], "%.*s %s%.*s %.24s", (int)strcspn( request, " " ), request,
                 strstr( host, "localhost" ) ? "other" : "", len, path, good ? "yes" : auth[0] ? auth : "no" );
    if ((both || !strncmp( path, "/auth", 5 )) && !good)
        sprintf( answer, "HTTP/1.1 401 Who\r\nConnection: close\r\n%sWWW-Authenticate: Basic realm=\"winetest\"\r\n"
                 "Content-Length: 0\r\n\r\n",
                 both ? "WWW-Authenticate: Digest realm=\"winetest\", qop=\"auth\", algorithm=MD5, nonce=\"0123456789abcdef\"\r\n" : "" );
    else
    {
        if (both || !strncmp( path, "/auth", 5 )) path += 5;
        if (!strncmp( path, "/other", 6 ) || !strncmp( path, "/same", 5 ))
        {
            other = (path[1] == 'o') == !strstr( host, "localhost" ) ? "localhost" : "127.0.0.1";
            path += path[1] == 'o' ? 6 : 5;
            sprintf( answer, "HTTP/1.1 302 There\r\nConnection: close\r\nLocation: http://%s:%u/credentials%.*s\r\n"
                     "Content-Length: 0\r\n\r\n", other, port, (int)strcspn( path, " " ), path );
        }
        else sprintf( answer, "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: %d\r\n\r\n%s", (int)strlen( new_content ),
                      strncmp( request, "HEAD ", 5 ) ? new_content : "" );
    }
    send( s, answer, strlen( answer ), 0 );
}

/* The answer to HEAD does not tell the size of the file, and maybe the one to GET neither. */
static void send_sizeless_answer( SOCKET s, const char *request, const char *path )
{
    static const struct { const char *path, *head; } tests[] =
    {
        { "/length ", "200 OK\r\nContent-Length: 22\r\n" },
        { "/dated ", "200 OK\r\nContent-Length: 22\r\nLast-Modified: Sat, 03 Feb 2001 04:05:06 GMT\r\n" },
        { "/range ", "206 Partial\r\nContent-Length: 22\r\nContent-Range: bytes 0-21/22\r\n" },
        { "/part ", "206 Partial\r\nContent-Length: 22\r\nContent-Range: bytes 0-21/40\r\n" },
        { "/unknown ", "206 Partial\r\nContent-Length: 22\r\nContent-Range: bytes 0-21/*\r\n" },
        { "/nothing ", "200 OK\r\n" },
        { "/bad ", "416 Range\r\nContent-Length: 0\r\n" },
        { "/missing ", "404 Missing\r\nContent-Length: 0\r\n" },
        { "/huge ", "206 Partial\r\nContent-Length: 2147483647\r\nContent-Range: bytes 0-2147483646/3000000000\r\n" },
        /* the size is the number that stands for an unknown one */
        { "/most ", "206 Partial\r\nContent-Length: 2147483647\r\nContent-Range: bytes 0-2147483646/18446744073709551615\r\n" },
        { "/most-whole ", "206 Partial\r\nContent-Length: 22\r\nContent-Range: bytes 0-18446744073709551614/18446744073709551615\r\n" },
        { "/most-length ", "200 OK\r\nContent-Length: 18446744073709551615\r\n" },
        { "/most-head ", "206 Partial\r\nContent-Length: 22\r\nContent-Range: bytes 0-21/22\r\n" },
    };
    char answer[512];
    unsigned int i;

    if (!strncmp( request, "HEAD ", 5 ))
    {
        InterlockedIncrement( &head_count );
        sprintf( answer, "HTTP/1.1 200 OK\r\nConnection: close\r\n%s\r\n",
                 !strncmp( path, "/dated ", 7 ) ? "Last-Modified: Sat, 03 Feb 2001 04:05:06 GMT\r\n" :
                 !strncmp( path, "/most-head ", 11 ) ? "Content-Length: 18446744073709551615\r\n" : "" );
        send( s, answer, strlen( answer ), 0 );
        return;
    }
    if (InterlockedIncrement( &get_count ) == 1)
    {
        get_header( request, "\r\nRange: ", last_range, sizeof(last_range) );
        get_header( request, "\r\nIf-Unmodified-Since: ", last_condition, sizeof(last_condition) );
    }
    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        if (strncmp( path, tests[i].path, strlen( tests[i].path ) )) continue;
        sprintf( answer, "HTTP/1.1 %sConnection: close\r\n\r\n%s", tests[i].head,
                 strstr( tests[i].head, "Length: 0" ) ? "" : new_content );
        if (!strncmp( path, "/huge ", 6 ) && !strstr( request, "\r\nRange: " ))
            sprintf( answer, "HTTP/1.1 200 OK\r\nContent-Length: 3000000000\r\nConnection: close\r\n\r\n%s", new_content );
        send( s, answer, strlen( answer ), 0 );
    }
}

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
    if (!strncmp( path, "/sizeless/", 10 ))
    {
        send_sizeless_answer( s, request, path + 9 );
        return;
    }
    if (!strncmp( path, "/credentials/", 13 ))
    {
        send_credentials_answer( s, request, path + 12 );
        return;
    }
    if (!strncmp( path, "/continue ", 10 ))
    {
        if (body)
        {
            get_header( request, "\r\nRange: ", last_range, sizeof(last_range) );
            get_header( request, "\r\nIf-Unmodified-Since: ", last_condition, sizeof(last_condition) );
        }
        send_continue_answer( s, body );
        return;
    }
    if (!strncmp( path, "/whole", 6 ) || !strncmp( path, "/part", 5 ))
    {
        if (body) status = 206;
        if (!strncmp( path, "/whole", 6 )) extra = "Content-Range: bytes 0-21/22\r\n";
        if (!strncmp( path, "/part ", 6 )) extra = "Content-Range: bytes 0-21/40\r\n";
    }
    if (!strncmp( path, "/auth ", 6 ))
    {
        get_header( request, "\r\nAuthorization: ", last_auth, sizeof(last_auth) );
        if (!last_auth[0])
        {
            sprintf( head, "HTTP/1.1 401 Who\r\nConnection: close\r\nWWW-Authenticate: Basic realm=\"winetest\"\r\n"
                     "Content-Length: 0\r\n\r\n" );
            send( s, head, strlen( head ), 0 );
            return;
        }
    }
    if (!strncmp( path, "/headers/", 9 )) check_changing_headers( request );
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
        ok( state == (transient ? BG_JOB_STATE_TRANSIENT_ERROR : BG_JOB_STATE_ERROR), "got state %d\n", state );
        check_error( job, expect );
        hr = IBackgroundCopyJob_Complete( job );
        ok( hr == BG_S_PARTIAL_COMPLETE, "got %#lx\n", hr );
        check_target( old_content );
        IBackgroundCopyJob_Release( job );
    }
    winetest_pop_context();
}

/* without a size in the answer to HEAD the one to GET has to tell it */
static void test_sizeless( const char *path, HRESULT expect )
{
    winetest_push_context( "%s", path );
    head_count = get_count = 0;
    last_range[0] = last_condition[0] = 0;
    if (expect) test_partial( path, expect, FALSE );
    else test_success( path );
    ok( head_count == 1 || broken( head_count > 1 && expect == BG_E_MISSING_FILE_SIZE ), "got %ld HEAD requests\n", head_count );
    ok( get_count == 1 || broken( get_count > 1 && expect ), "got %ld GET requests\n", get_count );
    ok( !strcmp( last_range, "bytes=0-2147483646" ), "got range %s\n", last_range );
    ok( !strcmp( last_condition, strstr( path, "dated" ) ? "Sat, 03 Feb 2001 04:05:06 GMT" : "" ), "got condition %s\n", last_condition );
    winetest_pop_context();
}

static void test_impossible_size( const char *path, LONG requests )
{
    IBackgroundCopyJob *job;
    BG_JOB_STATE state;
    HRESULT hr;

    winetest_push_context( "%s", path );
    get_count = 0;
    if ((job = start_job( path )))
    {
        state = wait_job( job );
        ok( state == BG_JOB_STATE_ERROR, "got state %d\n", state );
        check_error_context( job, BG_ERROR_CONTEXT_LOCAL_FILE, E_INVALIDARG );
        ok( get_count == requests, "got %ld GET requests\n", get_count );
        hr = IBackgroundCopyJob_Cancel( job );
        ok( hr == S_OK, "got %#lx\n", hr );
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
    check_error( job, BG_E_MISSING_FILE_SIZE );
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
            ok( state == BG_JOB_STATE_TRANSIENT_ERROR, "got state %d\n", state );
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
        ok( state == BG_JOB_STATE_TRANSIENT_ERROR, "got state %d\n", state );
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
        ok( state == BG_JOB_STATE_TRANSIENT_ERROR, "got state %d\n", state );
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

static void check_state( IBackgroundCopyJob *job, BG_JOB_STATE expect )
{
    BG_JOB_STATE state = ~0u;
    HRESULT hr;

    hr = IBackgroundCopyJob_GetState( job, &state );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( state == expect, "got state %d, expected %d\n", state, expect );
}

static void check_no_error( IBackgroundCopyJob *job )
{
    IBackgroundCopyError *error;
    HRESULT hr;

    hr = IBackgroundCopyJob_GetError( job, &error );
    ok( hr == BG_E_ERROR_INFORMATION_UNAVAILABLE, "got %#lx\n", hr );
    if (hr == S_OK) IBackgroundCopyError_Release( error );
}

#define check_progress( job, transferred, total, files ) check_progress_( __LINE__, job, transferred, total, files )
static void check_progress_( int line, IBackgroundCopyJob *job, UINT64 transferred, UINT64 total, ULONG files )
{
    BG_JOB_PROGRESS progress;
    HRESULT hr;

    hr = IBackgroundCopyJob_GetProgress( job, &progress );
    ok_(__FILE__, line)( hr == S_OK, "got %#lx\n", hr );
    ok_(__FILE__, line)( progress.BytesTransferred == transferred, "got %I64u bytes\n", progress.BytesTransferred );
    ok_(__FILE__, line)( progress.BytesTotal == total, "got total %I64u\n", progress.BytesTotal );
    ok_(__FILE__, line)( progress.FilesTransferred == files, "got %lu files\n", progress.FilesTransferred );
}

static ULONG get_error_count( IBackgroundCopyJob *job )
{
    ULONG count = ~0u;
    HRESULT hr;

    hr = IBackgroundCopyJob_GetErrorCount( job, &count );
    ok( hr == S_OK, "got %#lx\n", hr );
    return count;
}

static void start_continue( enum server_mode mode, BOOL waits )
{
    server_mode = mode;
    server_waits = waits;
    head_count = get_count = 0;
    last_range[0] = last_condition[0] = 0;
    ResetEvent( slow_started );
    ResetEvent( slow_release );
}

/* the content that has arrived, when no more comes */
static UINT64 wait_progress( IBackgroundCopyJob *job )
{
    BG_JOB_PROGRESS progress;
    UINT64 last = 0;
    unsigned int i;
    HRESULT hr;

    for (i = 0; i < 100; i++)
    {
        hr = IBackgroundCopyJob_GetProgress( job, &progress );
        ok( hr == S_OK, "got %#lx\n", hr );
        if (progress.BytesTransferred && progress.BytesTransferred == last) break;
        last = progress.BytesTransferred;
        Sleep( 100 );
    }
    return last;
}

static void check_continue_target( unsigned int size, BOOL changed )
{
    char *buf = malloc( CONTINUE_SIZE + 1 ), *content = malloc( CONTINUE_SIZE + 1 );
    DWORD len = 0;
    HANDLE file;

    get_continue_content( content, size, changed );
    file = CreateFileW( target, GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL );
    ok( file != INVALID_HANDLE_VALUE, "got error %lu\n", GetLastError() );
    ReadFile( file, buf, CONTINUE_SIZE + 1, &len, NULL );
    CloseHandle( file );
    ok( len == size, "got %lu bytes\n", len );
    ok( !memcmp( buf, content, min( len, size ) ), "got another content\n" );
    free( buf );
    free( content );
}

/* A job goes on where it was suspended, when the server can do that and the file is still the same. The numbers of requests are
 * those of a service that asks once more only when it has to. */
static void test_continue( enum server_mode mode, BOOL range, LONG expect_heads, LONG expect_gets )
{
    BOOL changed = mode == MODE_CHANGED || mode == MODE_CHANGED_SHORT || mode == MODE_CHANGED_SILENT;
    unsigned int size = mode == MODE_CHANGED ? 200000 : mode == MODE_CHANGED_SHORT ? 900 : CONTINUE_SIZE;
    IBackgroundCopyJob *job;
    BG_JOB_STATE state;
    char expect[64] = "";
    UINT64 first;
    HRESULT hr;
    DWORD ret;

    winetest_push_context( "mode %d", mode );
    start_continue( mode, TRUE );
    if ((job = start_job( "/continue" )))
    {
        ret = WaitForSingleObject( slow_started, 30000 );
        ok( !ret, "the transfer did not start\n" );
        first = wait_progress( job );
        ok( first > 900 && first <= CONTINUE_FIRST, "got %I64u bytes\n", first );
        check_state( job, BG_JOB_STATE_TRANSFERRING );
        hr = IBackgroundCopyJob_Suspend( job );
        ok( hr == S_OK, "got %#lx\n", hr );
        check_state( job, BG_JOB_STATE_SUSPENDED );
        check_progress( job, first, CONTINUE_SIZE, 0 );
        check_no_error( job );
        ok( temp_size() == CONTINUE_SIZE, "got size %I64d\n", temp_size() );
        SetEvent( slow_release );
        Sleep( 100 );
        check_state( job, BG_JOB_STATE_SUSPENDED );
        check_progress( job, first, CONTINUE_SIZE, 0 );
        ok( get_count == 1, "got %ld requests\n", get_count );

        resume_job( job );
        state = wait_job( job );
        ok( state == BG_JOB_STATE_TRANSFERRED || broken( mode == MODE_WRONG_RANGE && state == BG_JOB_STATE_ERROR ),
            "got state %d\n", state );
        if (state == BG_JOB_STATE_ERROR)
        {
            /* Windows does not try it from the start */
            IBackgroundCopyJob_Cancel( job );
            IBackgroundCopyJob_Release( job );
            winetest_pop_context();
            return;
        }
        check_progress( job, size, size, 1 );
        check_no_error( job );
        if (range) sprintf( expect, "bytes=%I64u-%u", first, CONTINUE_SIZE - 1 );
        ok( !strcmp( last_range, expect ) || broken( mode == MODE_NO_RANGES && !last_range[0] ) /* asks again without */ ||
            broken( mode == MODE_NO_DATE && last_range[0] ) /* goes on without knowing whether it is the same file */,
            "got range %s\n", last_range );
        ok( head_count == expect_heads || broken( changed || get_count > expect_gets ), "got %ld HEAD requests\n", head_count );
        ok( get_count == expect_gets || broken( get_count > expect_gets ), "got %ld GET requests\n", get_count );
        ok( temp_size() == size, "got size %I64d\n", temp_size() );
        hr = IBackgroundCopyJob_Complete( job );
        ok( hr == S_OK, "got %#lx\n", hr );
        check_continue_target( size, changed );
        IBackgroundCopyJob_Release( job );
    }
    winetest_pop_context();
}

/* a connection that breaks is tried again after the delay, from where it was */
static void test_retry(void)
{
    IBackgroundCopyJob *job;
    BG_JOB_PROGRESS progress;
    BG_JOB_STATE state;
    char expect[64];
    unsigned int i;
    ULONG value;
    HRESULT hr;
    DWORD start;

    start_continue( MODE_RANGES, FALSE );
    if (!(job = create_job( "/continue" ))) return;
    hr = IBackgroundCopyJob_GetMinimumRetryDelay( job, &value );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( value == 600, "got %lu\n", value );
    hr = IBackgroundCopyJob_GetNoProgressTimeout( job, &value );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( value == 1209600, "got %lu\n", value );
    ok( !get_error_count( job ), "got %lu errors\n", get_error_count( job ) );

    resume_job( job );
    state = wait_job( job );
    ok( state == BG_JOB_STATE_TRANSIENT_ERROR, "got state %d\n", state );
    check_error( job, BG_E_CONNECTION_CLOSED );
    hr = IBackgroundCopyJob_GetProgress( job, &progress );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( progress.BytesTransferred > 900 && progress.BytesTransferred <= CONTINUE_FIRST, "got %I64u bytes\n",
        progress.BytesTransferred );
    ok( progress.BytesTotal == CONTINUE_SIZE, "got total %I64u\n", progress.BytesTotal );
    ok( get_error_count( job ) == 1, "got %lu errors\n", get_error_count( job ) );

    /* the new delay counts for the job that waits already */
    start = GetTickCount();
    hr = IBackgroundCopyJob_SetMinimumRetryDelay( job, 1 );
    ok( hr == S_OK, "got %#lx\n", hr );
    hr = IBackgroundCopyJob_GetMinimumRetryDelay( job, &value );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( value == 5, "got %lu\n", value );
    for (i = 0; i < 1000 && state != BG_JOB_STATE_TRANSFERRED; i++)
    {
        Sleep( 20 );
        IBackgroundCopyJob_GetState( job, &state );
    }
    ok( state == BG_JOB_STATE_TRANSFERRED, "got state %d\n", state );
    ok( GetTickCount() - start > 3500, "after %lu ms\n", GetTickCount() - start );
    sprintf( expect, "bytes=%I64u-%u", progress.BytesTransferred, CONTINUE_SIZE - 1 );
    ok( !strcmp( last_range, expect ), "got range %s\n", last_range );
    ok( get_count == 2, "got %ld requests\n", get_count );
    check_progress( job, CONTINUE_SIZE, CONTINUE_SIZE, 1 );
    check_no_error( job );
    ok( get_error_count( job ) == 1, "got %lu errors\n", get_error_count( job ) );
    hr = IBackgroundCopyJob_Complete( job );
    ok( hr == S_OK, "got %#lx\n", hr );
    hr = IBackgroundCopyJob_SetMinimumRetryDelay( job, 60 );
    ok( hr == BG_E_INVALID_STATE, "got %#lx\n", hr );
    hr = IBackgroundCopyJob_SetNoProgressTimeout( job, 60 );
    ok( hr == BG_E_INVALID_STATE, "got %#lx\n", hr );
    IBackgroundCopyJob_Release( job );

    /* no attempt but the first, when nothing may take time */
    if (!(job = create_job( "/status/500" ))) return;
    hr = IBackgroundCopyJob_SetNoProgressTimeout( job, 0 );
    ok( hr == S_OK, "got %#lx\n", hr );
    resume_job( job );
    state = wait_job( job );
    ok( state == BG_JOB_STATE_ERROR, "got state %d\n", state );
    check_error( job, MAKE_HRESULT( SEVERITY_ERROR, FACILITY_HTTP, 500 ) );
    IBackgroundCopyJob_Cancel( job );
    IBackgroundCopyJob_Release( job );

    /* no attempts any more after the time, and that is an error */
    if (!(job = create_job( "/status/500" ))) return;
    IBackgroundCopyJob_SetNoProgressTimeout( job, 2 );
    resume_job( job );
    state = wait_job( job );
    ok( state == BG_JOB_STATE_TRANSIENT_ERROR, "got state %d\n", state );
    for (i = 0; i < 1000 && state == BG_JOB_STATE_TRANSIENT_ERROR; i++)
    {
        Sleep( 20 );
        IBackgroundCopyJob_GetState( job, &state );
    }
    ok( state == BG_JOB_STATE_ERROR, "got state %d\n", state );
    check_error( job, MAKE_HRESULT( SEVERITY_ERROR, FACILITY_HTTP, 500 ) );
    IBackgroundCopyJob_Cancel( job );
    IBackgroundCopyJob_Release( job );
}

/* a file that is never the one whose size was told, and one that the server cannot send */
static void test_no_transfer( enum server_mode mode, BG_ERROR_CONTEXT context, HRESULT expect, LONG expect_gets )
{
    IBackgroundCopyJob *job;
    BG_JOB_STATE state;

    winetest_push_context( "mode %d", mode );
    start_continue( mode, FALSE );
    if ((job = start_job( "/continue" )))
    {
        state = wait_job( job );
        ok( state == BG_JOB_STATE_TRANSIENT_ERROR, "got state %d\n", state );
        check_error_context( job, context, expect );
        ok( get_count == expect_gets, "got %ld requests\n", get_count );
        IBackgroundCopyJob_Cancel( job );
        check_target( old_content );
        IBackgroundCopyJob_Release( job );
    }
    winetest_pop_context();
}

/* Suspend can be called for every job that is not done */
static void test_suspend(void)
{
    struct callback *callback;
    IBackgroundCopyJob *job;
    BG_JOB_STATE state;
    HRESULT hr;
    DWORD ret;
    GUID id;

    hr = IBackgroundCopyManager_CreateJob( manager, L"winetest empty", BG_JOB_TYPE_DOWNLOAD, &id, &job );
    ok( hr == S_OK, "got %#lx\n", hr );
    hr = IBackgroundCopyJob_Suspend( job );
    ok( hr == S_OK, "got %#lx\n", hr );
    hr = IBackgroundCopyJob_Resume( job );
    ok( hr == BG_E_EMPTY, "got %#lx\n", hr );
    check_state( job, BG_JOB_STATE_SUSPENDED );
    IBackgroundCopyJob_Cancel( job );
    hr = IBackgroundCopyJob_Suspend( job );
    ok( hr == BG_E_INVALID_STATE || broken( hr == CO_E_OBJNOTCONNECTED ) || broken( hr == 0x800401fd ), "got %#lx\n", hr );
    IBackgroundCopyJob_Release( job );

    /* after an error, which is gone then */
    if (!(job = start_job( "/status/404" ))) return;
    state = wait_job( job );
    ok( state == BG_JOB_STATE_ERROR, "got state %d\n", state );
    hr = IBackgroundCopyJob_Suspend( job );
    ok( hr == S_OK, "got %#lx\n", hr );
    check_state( job, BG_JOB_STATE_SUSPENDED );
    check_no_error( job );
    IBackgroundCopyJob_Cancel( job );
    IBackgroundCopyJob_Release( job );

    /* a job that waits for another attempt does not make it */
    if (!(job = start_job( "/status/500" ))) return;
    state = wait_job( job );
    ok( state == BG_JOB_STATE_TRANSIENT_ERROR, "got state %d\n", state );
    hr = IBackgroundCopyJob_Suspend( job );
    ok( hr == S_OK, "got %#lx\n", hr );
    check_no_error( job );
    IBackgroundCopyJob_SetMinimumRetryDelay( job, 5 );
    Sleep( 6000 );
    check_state( job, BG_JOB_STATE_SUSPENDED );
    IBackgroundCopyJob_Cancel( job );
    IBackgroundCopyJob_Release( job );

    /* a job that is ready is ready again after Resume, and tells it again */
    callback = create_callback( ACTION_NONE );
    if (!(job = create_job( "/file" ))) return;
    hr = IBackgroundCopyJob_SetNotifyInterface( job, (IUnknown *)&callback->IBackgroundCopyCallback_iface );
    ok( hr == S_OK, "got %#lx\n", hr );
    resume_job( job );
    ret = WaitForSingleObject( callback->done, 30000 );
    ok( !ret, "the callback was not called\n" );
    check_state( job, BG_JOB_STATE_TRANSFERRED );
    resume_job( job );
    check_state( job, BG_JOB_STATE_TRANSFERRED );
    hr = IBackgroundCopyJob_Suspend( job );
    ok( hr == S_OK, "got %#lx\n", hr );
    check_state( job, BG_JOB_STATE_SUSPENDED );
    check_progress( job, strlen( new_content ), strlen( new_content ), 1 );
    resume_job( job );
    ret = WaitForSingleObject( callback->done, 30000 );
    ok( !ret, "the callback was not called again\n" );
    check_state( job, BG_JOB_STATE_TRANSFERRED );
    ok( callback->transferred == 2, "got %ld calls\n", callback->transferred );
    IBackgroundCopyJob_Suspend( job );
    hr = IBackgroundCopyJob_Complete( job );
    ok( hr == S_OK, "got %#lx\n", hr );
    check_target( new_content );
    hr = IBackgroundCopyJob_Suspend( job );
    ok( hr == BG_E_INVALID_STATE, "got %#lx\n", hr );
    hr = IBackgroundCopyJob_Resume( job );
    ok( hr == BG_E_INVALID_STATE, "got %#lx\n", hr );
    IBackgroundCopyJob_Release( job );
    IBackgroundCopyCallback_Release( &callback->IBackgroundCopyCallback_iface );
}

/* files are the user's only after Complete, and the bytes of all are known before the first arrives */
static void test_two_files(void)
{
    IEnumBackgroundCopyFiles *files;
    BG_FILE_PROGRESS progress;
    IBackgroundCopyFile *file;
    IBackgroundCopyJob *job;
    WCHAR url[128], second[MAX_PATH];
    BG_JOB_PROGRESS total;
    HRESULT hr;
    DWORD ret;

    if (!(job = create_job( "/slow" ))) return;
    swprintf( url, ARRAY_SIZE(url), L"http://127.0.0.1:%u/file", port );
    swprintf( second, ARRAY_SIZE(second), L"%s2", target );
    hr = IBackgroundCopyJob_AddFile( job, url, second );
    ok( hr == S_OK, "got %#lx\n", hr );
    check_progress( job, 0, BG_SIZE_UNKNOWN, 0 );
    resume_job( job );
    ret = WaitForSingleObject( slow_started, 30000 );
    ok( !ret, "the transfer did not start\n" );
    hr = IBackgroundCopyJob_GetProgress( job, &total );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( total.BytesTotal == 1000 + strlen( new_content ), "got total %I64u\n", total.BytesTotal );
    ok( !total.FilesTransferred, "got %lu files\n", total.FilesTransferred );
    hr = IBackgroundCopyJob_Cancel( job );
    ok( hr == S_OK, "got %#lx\n", hr );
    SetEvent( slow_release );
    IBackgroundCopyJob_Release( job );

    if (!(job = start_job( "/file" ))) return;
    wait_job( job );
    hr = IBackgroundCopyJob_EnumFiles( job, &files );
    ok( hr == S_OK, "got %#lx\n", hr );
    hr = IEnumBackgroundCopyFiles_Next( files, 1, &file, NULL );
    ok( hr == S_OK, "got %#lx\n", hr );
    hr = IBackgroundCopyFile_GetProgress( file, &progress );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( progress.BytesTransferred == strlen( new_content ), "got %I64u bytes\n", progress.BytesTransferred );
    ok( !progress.Completed, "the file is completed\n" );
    hr = IBackgroundCopyJob_Complete( job );
    ok( hr == S_OK, "got %#lx\n", hr );
    hr = IBackgroundCopyFile_GetProgress( file, &progress );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( progress.Completed, "the file is not completed\n" );
    IBackgroundCopyFile_Release( file );
    IEnumBackgroundCopyFiles_Release( files );
    IBackgroundCopyJob_Release( job );
}

/* the program can change what goes with the requests while they are sent */
static void test_changing_options(void)
{
    IBackgroundCopyJobHttpOptions *options;
    WCHAR url[128], name[MAX_PATH], headers[2][1600];
    BG_AUTH_CREDENTIALS cred;
    IBackgroundCopyJob2 *job2;
    IBackgroundCopyJob *job;
    unsigned int i, count;
    BG_JOB_STATE state;
    HRESULT hr;

    for (i = 0; i < 2; i++)
    {
        unsigned int j, len = i ? 20 : 1500;

        lstrcpyW( headers[i], L"X-Winetest: " );
        for (j = 0; j < len; j++) headers[i][12 + j] = i ? 'b' : 'a';
        headers[i][12 + len] = 0;
    }
    if (!(job = create_job( "/headers/0" ))) return;
    for (i = 1; i < 40; i++)
    {
        swprintf( url, ARRAY_SIZE(url), L"http://127.0.0.1:%u/headers/%u", port, i );
        swprintf( name, ARRAY_SIZE(name), L"%s%u", target, i );
        hr = IBackgroundCopyJob_AddFile( job, url, name );
        ok( hr == S_OK, "got %#lx\n", hr );
    }
    hr = IBackgroundCopyJob_QueryInterface( job, &IID_IBackgroundCopyJobHttpOptions, (void **)&options );
    ok( hr == S_OK, "got %#lx\n", hr );
    hr = IBackgroundCopyJob_QueryInterface( job, &IID_IBackgroundCopyJob2, (void **)&job2 );
    ok( hr == S_OK, "got %#lx\n", hr );
    cred.Target = BG_AUTH_TARGET_SERVER;
    cred.Scheme = BG_AUTH_SCHEME_BASIC;
    changing_requests = changing_wrong = 0;

    /* Windows begins again after each change */
    for (count = 0; count < 100; count++)
    {
        hr = IBackgroundCopyJobHttpOptions_SetCustomHeaders( options, headers[count % 2] );
        if (hr != S_OK) break;
        cred.Credentials.Basic.UserName = (WCHAR *)(count % 2 ? L"somebody" : L"user");
        cred.Credentials.Basic.Password = (WCHAR *)(count % 2 ? L"else" : L"secret");
        hr = IBackgroundCopyJob2_SetCredentials( job2, &cred );
        if (hr != S_OK) break;
        if (!count) resume_job( job );
    }
    ok( hr == S_OK, "got %#lx after %u changes\n", hr, count );
    state = wait_job( job );
    ok( state == BG_JOB_STATE_TRANSFERRED, "got state %d\n", state );
    ok( changing_requests >= 40, "got %ld requests\n", changing_requests );
    ok( !changing_wrong, "%ld of %ld requests were wrong\n", changing_wrong, changing_requests );

    IBackgroundCopyJob2_Release( job2 );
    IBackgroundCopyJobHttpOptions_Release( options );
    IBackgroundCopyJob_Cancel( job );
    IBackgroundCopyJob_Release( job );
}

/* The job's credentials are for whoever asks for them, at each address of its own. */
static void test_credentials(void)
{
    static const struct
    {
        const char *path;
        BG_AUTH_SCHEME scheme;
        const WCHAR *password;
        HRESULT hr;
        const char *requests[6]; /* of the first half, the same follow with GET */
        BG_AUTH_SCHEME scheme2;
    }
    tests[] =
    {
        { "/ok", BG_AUTH_SCHEME_BASIC, L"secret", S_OK, { "/ok no" }},
        { "/auth/ok", BG_AUTH_SCHEME_BASIC, L"secret", S_OK, { "/auth/ok no", "/auth/ok yes" }},
        { "/other/ok", BG_AUTH_SCHEME_BASIC, L"secret", S_OK, { "/other/ok no", "other/ok no" }},
        { "/auth/other/ok", BG_AUTH_SCHEME_BASIC, L"secret", S_OK, { "/auth/other/ok no", "/auth/other/ok yes", "other/ok no" }},
        { "/auth/same/ok", BG_AUTH_SCHEME_BASIC, L"secret", S_OK, { "/auth/same/ok no", "/auth/same/ok yes", "/ok no" }},
        { "/other/auth/ok", BG_AUTH_SCHEME_BASIC, L"secret", S_OK, { "/other/auth/ok no", "other/auth/ok no", "other/auth/ok yes" }},
        { "/auth/other/auth/ok", BG_AUTH_SCHEME_BASIC, L"secret", S_OK, { "/auth/other/auth/ok no", "/auth/other/auth/ok yes",
          "other/auth/ok no", "other/auth/ok yes" }},
        { "/auth/ok", BG_AUTH_SCHEME_BASIC, L"wrong", 0x80190191, { "/auth/ok no", "/auth/ok Basic dXNlcjp3cm9uZw==" }},
        /* not for a server that doesn't take these */
        { "/auth/ok", BG_AUTH_SCHEME_DIGEST, L"secret", 0x80190191, { "/auth/ok no" }},
        { "/auth/ok", 0, NULL, 0x80190191, { "/auth/ok no" }},
        /* the server takes both, and we needn't know both */
        { "/both/ok", BG_AUTH_SCHEME_BASIC, L"secret", S_OK, { "/both/ok no", "/both/ok yes" }},
        { "/both/ok", BG_AUTH_SCHEME_BASIC, L"secret", S_OK, { "/both/ok no", "/both/ok yes" }, BG_AUTH_SCHEME_DIGEST },
        { "/auth/ok", BG_AUTH_SCHEME_BASIC, L"secret", S_OK, { "/auth/ok no", "/auth/ok yes" }, BG_AUTH_SCHEME_DIGEST },
    };
    IBackgroundCopyJob2 *job2;
    IBackgroundCopyJob *job;
    unsigned int i, j, k;
    BG_JOB_STATE state;
    char path[64];
    HRESULT hr;

    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        winetest_push_context( "%u", i );
        memset( credentials_requests, 0, sizeof(credentials_requests) );
        credentials_count = 0;
        sprintf( path, "/credentials%s", tests[i].path );
        if ((job = create_job( path )))
        {
            if (tests[i].scheme)
            {
                BG_AUTH_CREDENTIALS cred = { BG_AUTH_TARGET_SERVER, tests[i].scheme };

                hr = IBackgroundCopyJob_QueryInterface( job, &IID_IBackgroundCopyJob2, (void **)&job2 );
                ok( hr == S_OK, "got %#lx\n", hr );
                cred.Credentials.Basic.UserName = (WCHAR *)L"user";
                cred.Credentials.Basic.Password = (WCHAR *)tests[i].password;
                hr = IBackgroundCopyJob2_SetCredentials( job2, &cred );
                ok( hr == S_OK, "got %#lx\n", hr );
                if (tests[i].scheme2)
                {
                    cred.Scheme = tests[i].scheme2;
                    hr = IBackgroundCopyJob2_SetCredentials( job2, &cred );
                    ok( hr == S_OK, "got %#lx\n", hr );
                }
                IBackgroundCopyJob2_Release( job2 );
            }
            resume_job( job );
            state = wait_job( job );
            ok( state == (tests[i].hr ? BG_JOB_STATE_ERROR : BG_JOB_STATE_TRANSFERRED), "got state %d\n", state );
            if (state == BG_JOB_STATE_ERROR) check_error( job, tests[i].hr );
            for (j = k = 0; j < 2 && !(j && tests[i].hr); j++)
            {
                unsigned int l;

                for (l = 0; l < ARRAY_SIZE(tests[i].requests) && tests[i].requests[l]; l++, k++)
                {
                    char expect[64];

                    sprintf( expect, "%s %s", j ? "GET" : "HEAD", tests[i].requests[l] );
                    ok( !strcmp( credentials_requests[k], expect ), "%u: got %s, expected %s\n", k, credentials_requests[k], expect );
                }
            }
            ok( credentials_count == k || broken( tests[i].hr && credentials_count > k ) /* tries them again */, "got %ld requests, expected %u\n", credentials_count, k );
            IBackgroundCopyJob_Cancel( job );
            IBackgroundCopyJob_Release( job );
        }
        winetest_pop_context();
    }
}

/* The service ends, properly or not, and starts again for the next call. FALSE where only an administrator may do that. */
static BOOL restart_service( BOOL kill )
{
    SERVICE_STATUS_PROCESS status;
    SC_HANDLE scm, service;
    SERVICE_STATUS dummy;
    HANDLE process;
    unsigned int i;
    HRESULT hr;
    DWORD size;
    BOOL ret;

    scm = OpenSCManagerW( NULL, NULL, SC_MANAGER_CONNECT );
    ok( scm != NULL, "got error %lu\n", GetLastError() );
    service = OpenServiceW( scm, L"BITS", SERVICE_STOP | SERVICE_QUERY_STATUS );
    CloseServiceHandle( scm );
    if (!service)
    {
        win_skip( "no right to stop the service, error %lu\n", GetLastError() );
        return FALSE;
    }

    ret = QueryServiceStatusEx( service, SC_STATUS_PROCESS_INFO, (BYTE *)&status, sizeof(status), &size );
    ok( ret, "got error %lu\n", GetLastError() );
    process = OpenProcess( SYNCHRONIZE | (kill ? PROCESS_TERMINATE : 0), FALSE, status.dwProcessId );
    if (!process && kill)
    {
        win_skip( "no right to end the service, error %lu\n", GetLastError() );
        CloseServiceHandle( service );
        return FALSE;
    }
    IBackgroundCopyManager_Release( manager );
    manager = NULL;
    if (kill) ret = TerminateProcess( process, 1 );
    else ret = ControlService( service, SERVICE_CONTROL_STOP, &dummy );
    ok( ret, "got error %lu\n", GetLastError() );
    if (process && !strcmp( winetest_platform, "wine" ))
        ok( !WaitForSingleObject( process, 30000 ), "the service does not end\n" );
    CloseHandle( process );
    for (i = 0; i < 500; i++)
    {
        QueryServiceStatusEx( service, SC_STATUS_PROCESS_INFO, (BYTE *)&status, sizeof(status), &size );
        if (status.dwCurrentState == SERVICE_STOPPED) break;
        Sleep( 20 );
    }
    ok( status.dwCurrentState == SERVICE_STOPPED, "got state %lu\n", status.dwCurrentState );
    CloseServiceHandle( service );

    hr = CoCreateInstance( &CLSID_BackgroundCopyManager, NULL, CLSCTX_LOCAL_SERVER,
                           &IID_IBackgroundCopyManager, (void **)&manager );
    ok( hr == S_OK, "got %#lx\n", hr );
    return TRUE;
}

static IBackgroundCopyJob *get_job( const GUID *id )
{
    IBackgroundCopyJob *job = NULL;
    HRESULT hr;

    hr = IBackgroundCopyManager_GetJob( manager, id, &job );
    ok( hr == S_OK, "got %#lx\n", hr );
    return job;
}

/* a transfer goes on after the end of the service; what has arrived since the last time it was written down may come again */
static void test_restart_transfer( BOOL kill )
{
    IBackgroundCopyJob *job;
    unsigned int from, to;
    BG_JOB_STATE state;
    UINT64 first;
    HRESULT hr;
    DWORD ret;
    GUID id;

    winetest_push_context( "kill %d", kill );
    start_continue( MODE_RANGES, TRUE );
    if ((job = start_job( "/continue" )))
    {
        IBackgroundCopyJob_GetId( job, &id );
        ret = WaitForSingleObject( slow_started, 30000 );
        ok( !ret, "the transfer did not start\n" );
        first = wait_progress( job );
        if (!restart_service( kill ))
        {
            SetEvent( slow_release );
            IBackgroundCopyJob_Cancel( job );
            IBackgroundCopyJob_Release( job );
            winetest_pop_context();
            return;
        }
        IBackgroundCopyJob_Release( job );
        SetEvent( slow_release );
        check_target( old_content );

        if ((job = get_job( &id )))
        {
            state = wait_job( job );
            ok( state == BG_JOB_STATE_TRANSFERRED, "got state %d\n", state );
            check_progress( job, CONTINUE_SIZE, CONTINUE_SIZE, 1 );
            if (!kill)
            {
                ret = sscanf( last_range, "bytes=%u-%u", &from, &to );
                ok( ret == 2, "got range %s\n", last_range );
                ok( from == first, "got %u, expected %I64u\n", from, first );
            }
            ok( get_count == 2, "got %ld requests\n", get_count );
            check_target( old_content );
            hr = IBackgroundCopyJob_Complete( job );
            ok( hr == S_OK, "got %#lx\n", hr );
            check_continue_target( CONTINUE_SIZE, FALSE );
            IBackgroundCopyJob_Release( job );
        }
    }
    ok( temp_size() == -1, "a temporary file is left\n" );
    winetest_pop_context();
}

/* what a client can ask for is the same after the service has started again */
static void test_restart_properties(void)
{
    static const BG_JOB_STATE states[] = { BG_JOB_STATE_TRANSFERRED, BG_JOB_STATE_SUSPENDED, BG_JOB_STATE_ERROR };
    IBackgroundCopyJobHttpOptions *options;
    IBackgroundCopyJob *jobs[3], *job;
    IBackgroundCopyJob2 *job2;
    BG_JOB_TIMES times[3], now;
    BG_AUTH_CREDENTIALS cred;
    WCHAR *str;
    unsigned int i;
    BG_JOB_STATE state;
    GUID ids[3], done;
    HRESULT hr;
    ULONG value;

    jobs[0] = start_job( "/file" );
    jobs[1] = create_job( "/auth" );
    jobs[2] = start_job( "/status/404" );
    wait_job( jobs[0] );
    wait_job( jobs[2] );
    for (i = 0; i < ARRAY_SIZE(jobs); i++)
    {
        winetest_push_context( "job %u", i );
        hr = IBackgroundCopyJob_GetId( jobs[i], &ids[i] );
        ok( hr == S_OK, "got %#lx\n", hr );
        hr = IBackgroundCopyJob_SetDescription( jobs[i], L"a description" );
        ok( hr == S_OK, "got %#lx\n", hr );
        hr = IBackgroundCopyJob_SetNotifyFlags( jobs[i], BG_NOTIFY_JOB_ERROR );
        ok( hr == S_OK, "got %#lx\n", hr );
        hr = IBackgroundCopyJob_SetMinimumRetryDelay( jobs[i], 77 );
        ok( hr == S_OK, "got %#lx\n", hr );
        hr = IBackgroundCopyJob_SetNoProgressTimeout( jobs[i], 88 );
        ok( hr == S_OK, "got %#lx\n", hr );
        check_state( jobs[i], states[i] );
        winetest_pop_context();
    }
    hr = IBackgroundCopyJob_QueryInterface( jobs[1], &IID_IBackgroundCopyJobHttpOptions, (void **)&options );
    ok( hr == S_OK, "got %#lx\n", hr );
    hr = IBackgroundCopyJobHttpOptions_SetCustomHeaders( options, L"X-Winetest: yes" );
    ok( hr == S_OK, "got %#lx\n", hr );
    IBackgroundCopyJobHttpOptions_Release( options );
    hr = IBackgroundCopyJob_QueryInterface( jobs[1], &IID_IBackgroundCopyJob2, (void **)&job2 );
    ok( hr == S_OK, "got %#lx\n", hr );
    cred.Target = BG_AUTH_TARGET_SERVER;
    cred.Scheme = BG_AUTH_SCHEME_BASIC;
    cred.Credentials.Basic.UserName = (WCHAR *)L"user";
    cred.Credentials.Basic.Password = (WCHAR *)L"secret";
    hr = IBackgroundCopyJob2_SetCredentials( job2, &cred );
    ok( hr == S_OK, "got %#lx\n", hr );
    IBackgroundCopyJob2_Release( job2 );
    for (i = 0; i < ARRAY_SIZE(jobs); i++)
    {
        hr = IBackgroundCopyJob_GetTimes( jobs[i], &times[i] );
        ok( hr == S_OK, "got %#lx\n", hr );
        ok( times[i].CreationTime.dwHighDateTime, "no time\n" );
        ok( CompareFileTime( &times[i].ModificationTime, &times[i].CreationTime ) >= 0, "changed before it was made\n" );
        ok( !times[i].TransferCompletionTime.dwHighDateTime == !!i, "job %u: got %#lx\n", i,
            times[i].TransferCompletionTime.dwHighDateTime );
    }

    /* jobs that are done do not come back */
    job = create_job( "/file" );
    IBackgroundCopyJob_GetId( job, &done );
    IBackgroundCopyJob_Cancel( job );
    IBackgroundCopyJob_Release( job );

    if (!restart_service( FALSE ))
    {
        for (i = 0; i < ARRAY_SIZE(jobs); i++)
        {
            IBackgroundCopyJob_Cancel( jobs[i] );
            IBackgroundCopyJob_Release( jobs[i] );
        }
        return;
    }
    hr = IBackgroundCopyManager_GetJob( manager, &done, &job );
    ok( hr == BG_E_NOT_FOUND, "got %#lx\n", hr );

    for (i = 0; i < ARRAY_SIZE(jobs); i++)
    {
        IBackgroundCopyJob_Release( jobs[i] );
        winetest_push_context( "job %u", i );
        if ((jobs[i] = get_job( &ids[i] )))
        {
            check_state( jobs[i], states[i] );
            hr = IBackgroundCopyJob_GetDisplayName( jobs[i], &str );
            ok( hr == S_OK, "got %#lx\n", hr );
            ok( !lstrcmpW( str, L"winetest http" ), "got %s\n", debugstr_w( str ) );
            CoTaskMemFree( str );
            hr = IBackgroundCopyJob_GetDescription( jobs[i], &str );
            ok( hr == S_OK, "got %#lx\n", hr );
            ok( !lstrcmpW( str, L"a description" ), "got %s\n", debugstr_w( str ) );
            CoTaskMemFree( str );
            IBackgroundCopyJob_GetNotifyFlags( jobs[i], &value );
            ok( value == BG_NOTIFY_JOB_ERROR, "got %#lx\n", value );
            IBackgroundCopyJob_GetMinimumRetryDelay( jobs[i], &value );
            ok( value == 77, "got %lu\n", value );
            IBackgroundCopyJob_GetNoProgressTimeout( jobs[i], &value );
            ok( value == 88, "got %lu\n", value );
            ok( get_error_count( jobs[i] ) == (i == 2), "got %lu errors\n", get_error_count( jobs[i] ) );
            hr = IBackgroundCopyJob_GetTimes( jobs[i], &now );
            ok( hr == S_OK, "got %#lx\n", hr );
            ok( !memcmp( &now, &times[i], sizeof(now) ), "got other times\n" );
        }
        winetest_pop_context();
    }
    if (!jobs[0] || !jobs[1] || !jobs[2])
    {
        for (i = 0; i < ARRAY_SIZE(jobs); i++)
        {
            if (!jobs[i]) continue;
            IBackgroundCopyJob_Cancel( jobs[i] );
            IBackgroundCopyJob_Release( jobs[i] );
        }
        return;
    }
    check_progress( jobs[0], strlen( new_content ), strlen( new_content ), 1 );
    check_progress( jobs[1], 0, BG_SIZE_UNKNOWN, 0 );
    check_error( jobs[2], BG_E_HTTP_ERROR_404 );
    hr = IBackgroundCopyJob_QueryInterface( jobs[1], &IID_IBackgroundCopyJobHttpOptions, (void **)&options );
    ok( hr == S_OK, "got %#lx\n", hr );
    hr = IBackgroundCopyJobHttpOptions_GetCustomHeaders( options, &str );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( str && !lstrcmpW( str, L"X-Winetest: yes" ), "got %s\n", debugstr_w( str ) );
    CoTaskMemFree( str );
    IBackgroundCopyJobHttpOptions_Release( options );

    /* the server asks for the credentials */
    last_auth[0] = 0;
    resume_job( jobs[1] );
    state = wait_job( jobs[1] );
    ok( state == BG_JOB_STATE_TRANSFERRED, "got state %d\n", state );
    ok( !strcmp( last_auth, "Basic dXNlcjpzZWNyZXQ=" ), "got %s\n", last_auth );

    hr = IBackgroundCopyJob_Complete( jobs[0] );
    ok( hr == S_OK, "got %#lx\n", hr );
    check_target( new_content );
    for (i = 0; i < ARRAY_SIZE(jobs); i++)
    {
        IBackgroundCopyJob_Cancel( jobs[i] );
        IBackgroundCopyJob_Release( jobs[i] );
    }
    ok( temp_size() == -1, "a temporary file is left\n" );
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
    test_short( "/sizeless/huge", 3000000000 );
    test_chunked();
    test_sizeless( "/sizeless/length", S_OK );
    test_sizeless( "/sizeless/dated", S_OK );
    test_sizeless( "/sizeless/range", S_OK );
    test_sizeless( "/sizeless/part", BG_E_INVALID_SERVER_RESPONSE );
    test_sizeless( "/sizeless/unknown", BG_E_INVALID_SERVER_RESPONSE );
    test_sizeless( "/sizeless/nothing", BG_E_MISSING_FILE_SIZE );
    test_sizeless( "/sizeless/bad", BG_E_MISSING_FILE_SIZE );
    test_sizeless( "/sizeless/missing", 0x80190194 );
    test_sizeless( "/sizeless/most-whole", BG_E_INVALID_SERVER_RESPONSE );
    if (strcmp( winetest_platform, "wine" ))
    {
        /* Windows takes the number for a size, and can't make such a file */
        test_impossible_size( "/sizeless/most", 1 );
        test_impossible_size( "/sizeless/most-head", 0 );
    }
    else
    {
        test_sizeless( "/sizeless/most", BG_E_INVALID_SERVER_RESPONSE );
        test_sizeless( "/sizeless/most-length", BG_E_MISSING_FILE_SIZE );
        test_sizeless( "/sizeless/most-head", S_OK );
    }
    test_other_errors();
    test_suspend();
    test_two_files();
    test_changing_options();
    test_credentials();
    test_continue( MODE_RANGES, TRUE, 1, 2 );
    test_continue( MODE_NO_DATE, FALSE, 1, 2 );
    test_continue( MODE_NO_RANGES, TRUE, 1, 2 );
    test_continue( MODE_WRONG_RANGE, FALSE, 1, 3 );
    test_continue( MODE_NO_RANGE_NAME, FALSE, 1, 3 );
    test_continue( MODE_CHANGED, FALSE, 2, 3 );
    test_continue( MODE_CHANGED_SHORT, FALSE, 2, 3 );
    test_continue( MODE_CHANGED_SILENT, FALSE, 2, 3 );
    test_no_transfer( MODE_ALWAYS_CHANGED, BG_ERROR_CONTEXT_LOCAL_FILE, 0x80200024, 6 );
    test_no_transfer( MODE_BROKEN, BG_ERROR_CONTEXT_REMOTE_FILE, 0x801901f4, 4 );
    test_retry();
    test_restart_transfer( FALSE );
    test_restart_transfer( TRUE );
    test_restart_properties();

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
