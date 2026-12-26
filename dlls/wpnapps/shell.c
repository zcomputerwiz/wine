/*
 * The way of a notification to the shell (wine/wex_toast.h) and of its events back
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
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

/* One worker thread for each process, while there is something to do. It has the connection; the application's threads leave
 * a request for it and go on, so a shell that hangs blocks none of them. Only the question for the setting waits, for a
 * limited time. */

#define COBJMACROS
#include <stdarg.h>
#include <stdlib.h>
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <roapi.h>
#include <winstring.h>

#include "private.h"

#include <wine/debug.h>
#include <wine/list.h>
#include <wine/wex_pipe.h>
#include <wine/wex_toast.h>

WINE_DEFAULT_DEBUG_CHANNEL(wpnapps);

C_ASSERT( TOAST_TITLE_MAX == WEX_TOAST_TITLE_MAX && TOAST_TEXT_MAX == WEX_TOAST_TEXT_MAX );
C_ASSERT( TOAST_TAG_MAX == WEX_TOAST_TAG_MAX && TOAST_PICTURE_MAX == WEX_TOAST_PICTURE_MAX );

#define CONNECT_MS      1000    /* every instance of the pipe is taken */
#define WRITE_MS        3000
#define SETTING_MS      2000    /* an application's thread waits this long for its setting */
#define LINGER_MS       5000    /* the worker stays for more */
#define REQUESTS_MAX    64      /* an application that shows more while the shell hangs loses them */

struct request
{
    struct list entry;          /* in requests or, for a setting, in questions */
    LONG ref;
    struct toast *toast;        /* WEX_TOAST_SHOW */
    HANDLE done;                /* WEX_TOAST_SETTING */
    HRESULT result;
    struct wex_toast_header *message;
};

/* a toast that the shell has or is about to get */
struct live
{
    struct list entry;
    UINT32 number;
    struct toast *toast;
};

static CRITICAL_SECTION worker_cs;
static CRITICAL_SECTION_DEBUG worker_cs_debug =
{
    0, 0, &worker_cs,
    { &worker_cs_debug.ProcessLocksList, &worker_cs_debug.ProcessLocksList },
      0, 0, { (DWORD_PTR)(__FILE__ ": worker_cs") }
};
static CRITICAL_SECTION worker_cs = { &worker_cs_debug, -1, 0, 0, 0, 0 };

static struct list requests = LIST_INIT( requests );    /* for the worker */
static struct list lives = LIST_INIT( lives );
static UINT32 last_number;
static HANDLE wake;
static BOOL running;

static void release_request( struct request *request )
{
    if (InterlockedDecrement( &request->ref )) return;
    if (request->toast) toast_release( request->toast );
    if (request->done) CloseHandle( request->done );
    free( request->message );
    free( request );
}

/* ---- the worker ---- */

struct connection
{
    HANDLE pipe;
    HANDLE read_event, write_event;
    OVERLAPPED ov;
    BOOL reading;
    struct wex_toast_header buffer;
    struct list questions;      /* settings asked for, not answered yet */
};

static BOOL connect_shell( struct connection *connection )
{
    BYTE user[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    WCHAR name[256], *sid;
    DWORD session, size;
    HANDLE token;
    BOOL ret;

    if (connection->pipe != INVALID_HANDLE_VALUE) return TRUE;
    if (!ProcessIdToSessionId( GetCurrentProcessId(), &session )) return FALSE;
    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token )) return FALSE;
    ret = GetTokenInformation( token, TokenUser, user, sizeof(user), &size );
    CloseHandle( token );
    if (!ret || !ConvertSidToStringSidW( ((TOKEN_USER *)user)->User.Sid, &sid )) return FALSE;
    swprintf( name, ARRAY_SIZE(name), L"%s%s-%lu", WEX_TOAST_PIPE_PREFIX, sid, session );
    LocalFree( sid );
    if ((connection->pipe = wex_pipe_connect( name, CONNECT_MS )) == INVALID_HANDLE_VALUE)
    {
        WARN( "the shell takes no notifications: %lu\n", GetLastError() );
        return FALSE;
    }
    /* before anything is sent: another program could have the name */
    if (!wex_pipe_server_is_shell( connection->pipe ))
    {
        ERR( "%s is not the shell's\n", debugstr_w( name ) );
        CloseHandle( connection->pipe );
        connection->pipe = INVALID_HANDLE_VALUE;
        return FALSE;
    }
    return TRUE;
}

static void answer_question( struct request *request, HRESULT hr )
{
    request->result = hr;
    SetEvent( request->done );
    release_request( request );
}

/* the shell is gone or sent something wrong: what it had ends without an event */
static void disconnect( struct connection *connection )
{
    struct request *request, *next_request;
    struct live *live, *next;
    struct list dropped;
    DWORD size;

    if (connection->pipe == INVALID_HANDLE_VALUE) return;
    if (connection->reading)
    {
        CancelIoEx( connection->pipe, &connection->ov );
        GetOverlappedResult( connection->pipe, &connection->ov, &size, TRUE );
        connection->reading = FALSE;
    }
    CloseHandle( connection->pipe );
    connection->pipe = INVALID_HANDLE_VALUE;
    LIST_FOR_EACH_ENTRY_SAFE( request, next_request, &connection->questions, struct request, entry )
    {
        list_remove( &request->entry );
        answer_question( request, WPN_E_PLATFORM_UNAVAILABLE );
    }
    list_init( &dropped );
    EnterCriticalSection( &worker_cs );
    list_move_tail( &dropped, &lives );
    /* those not sent yet stay */
    LIST_FOR_EACH_ENTRY( request, &requests, struct request, entry )
        LIST_FOR_EACH_ENTRY_SAFE( live, next, &dropped, struct live, entry )
            if (request->message->kind == WEX_TOAST_SHOW && live->number == request->message->number)
            {
                list_remove( &live->entry );
                list_add_tail( &lives, &live->entry );
            }
    LeaveCriticalSection( &worker_cs );
    LIST_FOR_EACH_ENTRY_SAFE( live, next, &dropped, struct live, entry )
    {
        toast_release( live->toast );
        free( live );
    }
}

/* takes a toast off the list; the caller has its reference */
static struct toast *end_live( UINT32 number )
{
    struct live *live, *found = NULL;
    struct toast *toast = NULL;

    EnterCriticalSection( &worker_cs );
    LIST_FOR_EACH_ENTRY( live, &lives, struct live, entry )
        if (live->number == number) { found = live; break; }
    if (found)
    {
        list_remove( &found->entry );
        toast = found->toast;
    }
    LeaveCriticalSection( &worker_cs );
    free( found );
    return toast;
}

static BOOL handle_answer( struct connection *connection, DWORD size )
{
    const struct wex_toast_header *message = &connection->buffer;
    struct request *request;
    struct toast *toast;

    if (!wex_toast_check_header( message, size )) return FALSE;
    switch (message->kind)
    {
    case WEX_TOAST_RESULT:
        LIST_FOR_EACH_ENTRY( request, &connection->questions, struct request, entry )
        {
            if (request->message->number != message->number) continue;
            list_remove( &request->entry );
            answer_question( request, message->value );
            return TRUE;
        }
        /* S_OK: shown now or later, with an event at the end; anything else is the end, S_FALSE one of a toast that is not
         * shown because notifications are turned off */
        if (message->value != S_OK && (toast = end_live( message->number )))
        {
            TRACE( "toast %u: %#x\n", message->number, message->value );
            if (FAILED(message->value)) toast_raise( toast, TOAST_FAILED, message->value );
            toast_release( toast );
        }
        return TRUE;
    case WEX_TOAST_ENDED:
        if ((toast = end_live( message->number )))
        {
            toast_raise( toast, TOAST_DISMISSED, message->value );
            toast_release( toast );
        }
        return TRUE;
    }
    return FALSE;
}

static BOOL send_request( struct connection *connection, struct request *request )
{
    DWORD done;

    /* the shell ends a connection that has been quiet: once more with a new one */
    if (connection->pipe != INVALID_HANDLE_VALUE)
    {
        if (!wex_pipe_io( connection->pipe, TRUE, request->message, request->message->size, &done, connection->write_event, WRITE_MS ))
            return TRUE;
        disconnect( connection );
    }
    return connect_shell( connection ) &&
           !wex_pipe_io( connection->pipe, TRUE, request->message, request->message->size, &done, connection->write_event, WRITE_MS );
}

static void do_request( struct connection *connection, struct request *request )
{
    struct toast *toast;

    /* there is nothing to hide in a shell that does not know us */
    if (request->message->kind == WEX_TOAST_HIDE && connection->pipe == INVALID_HANDLE_VALUE)
    {
        release_request( request );
        return;
    }
    if (request->message->kind == WEX_TOAST_SETTING) list_add_tail( &connection->questions, &request->entry );
    if (send_request( connection, request ))
    {
        if (request->message->kind != WEX_TOAST_SETTING) release_request( request );
        return;
    }
    if (request->message->kind == WEX_TOAST_SETTING)
    {
        /* disconnect() may have answered it */
        struct request *other;

        LIST_FOR_EACH_ENTRY( other, &connection->questions, struct request, entry )
            if (other == request)
            {
                list_remove( &request->entry );
                answer_question( request, WPN_E_PLATFORM_UNAVAILABLE );
                break;
            }
        return;
    }
    /* Without a shell nothing is shown, as with notifications turned off: no event. */
    if (request->message->kind == WEX_TOAST_SHOW && (toast = end_live( request->message->number ))) toast_release( toast );
    release_request( request );
}

static DWORD CALLBACK worker_proc( void *module )
{
    struct connection connection = { INVALID_HANDLE_VALUE };
    struct request *request;
    HANDLE events[2];
    struct list *entry;
    DWORD wait, size;
    BOOL idle;

    SetThreadDescription( GetCurrentThread(), L"wine_wpnapps" );
    list_init( &connection.questions );
    connection.read_event = CreateEventW( NULL, TRUE, FALSE, NULL );
    connection.write_event = CreateEventW( NULL, TRUE, FALSE, NULL );

    for (;;)
    {
        EnterCriticalSection( &worker_cs );
        if ((entry = list_head( &requests ))) list_remove( entry );
        idle = list_empty( &lives );
        LeaveCriticalSection( &worker_cs );
        if (entry)
        {
            request = LIST_ENTRY( entry, struct request, entry );
            do_request( &connection, request );
            continue;
        }
        if (connection.pipe != INVALID_HANDLE_VALUE && !connection.reading)
        {
            memset( &connection.ov, 0, sizeof(connection.ov) );
            connection.ov.hEvent = connection.read_event;
            ResetEvent( connection.read_event );
            if (!ReadFile( connection.pipe, &connection.buffer, sizeof(connection.buffer), NULL, &connection.ov ) &&
                GetLastError() != ERROR_IO_PENDING)
            {
                disconnect( &connection );
                continue;
            }
            connection.reading = TRUE;
        }
        events[0] = wake;
        events[1] = connection.read_event;
        wait = WaitForMultipleObjects( connection.reading ? 2 : 1, events, FALSE,
                                       connection.reading && !idle ? INFINITE : LINGER_MS );
        if (wait == WAIT_OBJECT_0 + 1)
        {
            connection.reading = FALSE;
            if (!GetOverlappedResult( connection.pipe, &connection.ov, &size, FALSE ) || !handle_answer( &connection, size ))
                disconnect( &connection );
        }
        else if (wait != WAIT_OBJECT_0)
        {
            EnterCriticalSection( &worker_cs );
            if (list_empty( &requests ) && list_empty( &lives )) running = FALSE;
            idle = !running;
            LeaveCriticalSection( &worker_cs );
            if (idle) break;
        }
    }
    disconnect( &connection );
    CloseHandle( connection.read_event );
    CloseHandle( connection.write_event );
    FreeLibraryAndExitThread( module, 0 );
    return 0;
}

/* leaves a request for the worker, whose reference it takes over; toast: one to be shown */
static HRESULT queue_request( struct request *request )
{
    struct live *live = NULL;
    HMODULE module;
    HANDLE thread;
    HRESULT hr = S_OK;

    if (request->toast && !(live = calloc( 1, sizeof(*live) )))
    {
        release_request( request );
        return E_OUTOFMEMORY;
    }
    EnterCriticalSection( &worker_cs );
    if (!wake) wake = CreateEventW( NULL, FALSE, FALSE, NULL );
    if (!wake) hr = E_OUTOFMEMORY;
    else if (list_count( &requests ) >= REQUESTS_MAX) hr = WPN_E_TOAST_NOTIFICATION_DROPPED;
    else if (!running)
    {
        if (GetModuleHandleExW( GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (const WCHAR *)worker_proc, &module ))
        {
            if ((thread = CreateThread( NULL, 0, worker_proc, module, 0, NULL )))
            {
                CloseHandle( thread );
                running = TRUE;
            }
            else FreeLibrary( module );
        }
        if (!running) hr = E_OUTOFMEMORY;
    }
    if (SUCCEEDED(hr))
    {
        if (live)
        {
            live->number = request->message->number;
            toast_addref( (live->toast = request->toast) );
            list_add_tail( &lives, &live->entry );
        }
        list_add_tail( &requests, &request->entry );
        SetEvent( wake );
    }
    LeaveCriticalSection( &worker_cs );
    if (FAILED(hr))
    {
        free( live );
        release_request( request );
    }
    return hr;
}

static struct request *create_request( UINT16 kind, UINT32 size )
{
    struct request *request;

    if (!(request = calloc( 1, sizeof(*request) ))) return NULL;
    if (!(request->message = calloc( 1, size )))
    {
        free( request );
        return NULL;
    }
    request->ref = 1;
    request->message->magic = WEX_TOAST_MAGIC;
    request->message->version = WEX_TOAST_VERSION;
    request->message->kind = kind;
    request->message->size = size;
    do request->message->number = InterlockedIncrement( (LONG *)&last_number );
    while (!request->message->number);
    return request;
}

static void add_string( WCHAR **p, const WCHAR *str, UINT32 len )
{
    memcpy( *p, str, len * sizeof(WCHAR) );
    *p += len;
}

/* id: the name a desktop program gives itself, NULL for an application, which the shell knows by its token */
static struct request *create_show_request( UINT16 kind, const WCHAR *id, const struct toast_content *content,
                                            HSTRING tag, HSTRING group, UINT32 expires_ms )
{
    struct wex_toast_show show = { .expires_ms = expires_ms }, *message;
    const WCHAR *tag_str, *group_str;
    struct request *request;
    UINT32 size, len;
    WCHAR *p;

    if (id && wcslen( id ) > WEX_TOAST_ID_MAX) return NULL;
    show.id_len = id ? wcslen( id ) : 0;
    tag_str = WindowsGetStringRawBuffer( tag, &len );
    show.tag_len = len;
    group_str = WindowsGetStringRawBuffer( group, &len );
    show.group_len = len;
    if (content)
    {
        show.title_len = wcslen( content->title );
        show.text_len = wcslen( content->text );
        if (content->picture)
        {
            show.picture_width = content->picture_width;
            show.picture_height = content->picture_height;
        }
    }
    if (!(size = wex_toast_show_size( &show )) || !(request = create_request( kind, size ))) return NULL;
    show.hdr = *request->message;
    message = (struct wex_toast_show *)request->message;
    *message = show;
    p = (WCHAR *)(message + 1);
    if (id) add_string( &p, id, show.id_len );
    if (content)
    {
        add_string( &p, content->title, show.title_len );
        add_string( &p, content->text, show.text_len );
    }
    add_string( &p, tag_str, show.tag_len );
    add_string( &p, group_str, show.group_len );
    if ((p - (WCHAR *)(message + 1)) & 1) *p++ = 0;
    if (show.picture_width) memcpy( p, content->picture, (SIZE_T)show.picture_width * show.picture_height * 4 );
    return request;
}

/* ---- for the notifier ---- */

/* Is the id of a desktop program registered? The shell looks as well. */
BOOL shell_id_registered( const WCHAR *id )
{
    WCHAR key[WEX_TOAST_ID_MAX + 64];
    HKEY hkey;

    if (!id[0] || wcslen( id ) > WEX_TOAST_ID_MAX || wcschr( id, '\\' )) return FALSE;
    swprintf( key, ARRAY_SIZE(key), L"Software\\Classes\\AppUserModelId\\%s", id );
    if (RegOpenKeyExW( HKEY_CURRENT_USER, key, 0, KEY_QUERY_VALUE, &hkey )) return FALSE;
    RegCloseKey( hkey );
    return TRUE;
}

HRESULT shell_show_toast( const WCHAR *id, struct toast *toast )
{
    struct toast_content *content;
    struct request *request;
    HSTRING xml, tag, group;
    ULARGE_INTEGER now;
    INT64 expiration;
    UINT32 expires_ms = 0;
    FILETIME time;
    HRESULT hr;
    BOOL popup;

    if (!(content = calloc( 1, sizeof(*content) ))) return E_OUTOFMEMORY;
    if (SUCCEEDED(hr = toast_get_values( toast, &xml, &tag, &group, &expiration, &popup )))
    {
        if (expiration)
        {
            GetSystemTimeAsFileTime( &time );
            now.LowPart = time.dwLowDateTime;
            now.HighPart = time.dwHighDateTime;
            if (expiration <= (INT64)now.QuadPart) popup = FALSE;   /* over already */
            else expires_ms = min( (expiration - (INT64)now.QuadPart) / 10000 + 1, 0x7fffffff );
        }
        if (!popup) TRACE( "nothing to pop up\n" );
        else if (FAILED(hr = toast_read_content( WindowsGetStringRawBuffer( xml, NULL ), content )))
            WARN( "the content cannot be read, hr %#lx\n", hr );
        else if (!(request = create_show_request( WEX_TOAST_SHOW, id, content, tag, group, expires_ms ))) hr = E_OUTOFMEMORY;
        else
        {
            toast_addref( (request->toast = toast) );
            hr = queue_request( request );
        }
        WindowsDeleteString( xml );
        WindowsDeleteString( tag );
        WindowsDeleteString( group );
    }
    free( content->picture );
    free( content );
    return hr;
}

HRESULT shell_hide_toast( struct toast *toast )
{
    struct request *request;
    struct live *live;
    UINT32 number = 0;

    EnterCriticalSection( &worker_cs );
    LIST_FOR_EACH_ENTRY( live, &lives, struct live, entry ) if (live->toast == toast) number = live->number;
    LeaveCriticalSection( &worker_cs );
    if (!number) return S_OK;
    if (!(request = create_request( WEX_TOAST_HIDE, sizeof(*request->message) ))) return E_OUTOFMEMORY;
    request->message->number = number;
    return queue_request( request );
}

HRESULT shell_get_setting( const WCHAR *id, NotificationSetting *setting )
{
    struct request *request;
    HRESULT hr;

    if (!(request = create_show_request( WEX_TOAST_SETTING, id, NULL, NULL, NULL, 0 ))) return E_OUTOFMEMORY;
    request->result = WPN_E_PLATFORM_UNAVAILABLE;
    if (!(request->done = CreateEventW( NULL, TRUE, FALSE, NULL )))
    {
        release_request( request );
        return E_OUTOFMEMORY;
    }
    InterlockedIncrement( &request->ref );
    if (SUCCEEDED(hr = queue_request( request )))
    {
        if (WaitForSingleObject( request->done, SETTING_MS )) hr = WPN_E_PLATFORM_UNAVAILABLE;
        else hr = request->result;
    }
    release_request( request );
    if (hr == WPN_E_PLATFORM_UNAVAILABLE)
    {
        WARN( "no answer from a shell, reporting notifications as turned off\n" );
        *setting = NotificationSetting_DisabledForUser;
        return S_OK;
    }
    if (FAILED(hr)) return hr;
    *setting = hr;
    return S_OK;
}
