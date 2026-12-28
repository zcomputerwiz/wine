/*
 * Win32 advapi functions
 *
 * Copyright 1995 Sven Verdoolaege
 * Copyright 1998 Juergen Schmied
 * Copyright 2003 Mike Hearn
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

#include <stdarg.h>

#include "windef.h"
#include "winbase.h"
#include "winerror.h"
#include "winternl.h"
#include "wmistr.h"
#define _WMI_SOURCE_
#include "evntrace.h"
#include "evntprov.h"

#include "wine/debug.h"
#include "wine/wex_eventlog.h"
#include "wine/wex_pipe.h"
#include "wine/wex_session0_use.h"

#include "advapi32_misc.h"

WINE_DEFAULT_DEBUG_CHANNEL(advapi);
WINE_DECLARE_DEBUG_CHANNEL(eventlog);

#define EVTLOG_HANDLE_MAGIC       0x4556544c   /* "EVTL" */
#define EVTLOG_CONNECT_TIMEOUT_MS 2000
#define EVTLOG_IO_TIMEOUT_MS      5000
#define EVTLOG_SMALL_REPLY        4096
#define EVTLOG_CLEAR_MAX_RETRIES  8

struct evtlog_file_header
{
    char      magic[8];
    DWORD     version;
    DWORD     next;
    ULONGLONG created;
    ULONGLONG written;
    ULONGLONG read;
    ULONGLONG reserved;
};

struct evtlog_client_handle
{
    DWORD            magic;
    CRITICAL_SECTION cs;
    HANDLE           pipe;
    HANDLE           event;       /* manual-reset event for overlapped wex_pipe_io */
    unsigned int     svc_handle;
    unsigned int     flags;       /* WEX_EVTLOG_OPEN_LOG or WEX_EVTLOG_OPEN_SOURCE */
    BOOL             stub;        /* TRUE: a plain prefix, which has no EventLog service */
    BOOL             backup;      /* TRUE: OpenBackupEventLog fallback handle */
    BYTE            *pending_w;   /* cached unread UTF-16 records for ReadEventLogA retries */
    DWORD            pending_w_size;
    DWORD            pending_w_pos;
    DWORD            pending_w_dir;
    WCHAR            name[256];
};

static void evtlog_disconnect_locked( struct evtlog_client_handle *h )
{
    if (h->pipe != INVALID_HANDLE_VALUE)
    {
        CloseHandle( h->pipe );
        h->pipe = INVALID_HANDLE_VALUE;
    }
    h->svc_handle = 0;
}

static struct evtlog_client_handle *evtlog_lock_handle( HANDLE handle )
{
    struct evtlog_client_handle *h = handle;

    if (!h || IsBadReadPtr( h, sizeof(*h) ) || h->magic != EVTLOG_HANDLE_MAGIC)
        return NULL;
    EnterCriticalSection( &h->cs );
    if (h->magic != EVTLOG_HANDLE_MAGIC)
    {
        LeaveCriticalSection( &h->cs );
        return NULL;
    }
    return h;
}

static struct evtlog_client_handle *evtlog_alloc_handle( unsigned int flags, const WCHAR *name )
{
    struct evtlog_client_handle *h;

    if (!(h = calloc( 1, sizeof(*h) )))
    {
        SetLastError( ERROR_OUTOFMEMORY );
        return NULL;
    }
    h->magic = EVTLOG_HANDLE_MAGIC;
    h->pipe = INVALID_HANDLE_VALUE;
    if (!(h->event = CreateEventW( NULL, TRUE, FALSE, NULL )))
    {
        DWORD err = GetLastError();
        free( h );
        SetLastError( err );
        return NULL;
    }
    InitializeCriticalSection( &h->cs );
    h->flags = flags;
    if (name) lstrcpynW( h->name, name, ARRAY_SIZE(h->name) );
    return h;
}

static void evtlog_free_handle( struct evtlog_client_handle *h )
{
    h->magic = 0;
    evtlog_disconnect_locked( h );
    free( h->pending_w );
    h->pending_w = NULL;
    LeaveCriticalSection( &h->cs );
    DeleteCriticalSection( &h->cs );
    CloseHandle( h->event );
    free( h );
}

/* Send one protocol request and read the full reply message (growing past EVTLOG_SMALL_REPLY via PeekNamedPipe
 * when needed). Uses wex_pipe.h helpers exclusively. Returns a Win32 transport error, or ERROR_SUCCESS with
 * *out_hdr and optional malloc'd *out_body / *out_body_size filled. */
static DWORD evtlog_call_locked( struct evtlog_client_handle *h, unsigned int op, unsigned int arg0,
                                 unsigned int arg1, const void *body, DWORD body_size,
                                 struct wex_evtlog_header *out_hdr, BYTE **out_body, DWORD *out_body_size )
{
    struct wex_evtlog_header hdr;
    BYTE *req, *reply;
    DWORD req_size = sizeof(hdr) + body_size;
    DWORD done = 0, cap = EVTLOG_SMALL_REPLY, err, left = 0, more = 0;

    if (out_body) *out_body = NULL;
    if (out_body_size) *out_body_size = 0;
    if (h->pipe == INVALID_HANDLE_VALUE) return RPC_S_SERVER_UNAVAILABLE;
    if (req_size > WEX_EVTLOG_MAX_MSG) return ERROR_INVALID_PARAMETER;

    hdr.magic   = WEX_EVTLOG_MAGIC;
    hdr.version = WEX_EVTLOG_VERSION;
    hdr.op      = op;
    hdr.size    = req_size;
    hdr.status  = 0;
    hdr.handle  = op == WEX_EVTLOG_OPEN ? 0 : h->svc_handle;
    hdr.arg[0]  = arg0;
    hdr.arg[1]  = arg1;

    if (!(req = malloc( req_size ))) return ERROR_OUTOFMEMORY;
    memcpy( req, &hdr, sizeof(hdr) );
    if (body_size) memcpy( req + sizeof(hdr), body, body_size );

    err = wex_pipe_io( h->pipe, TRUE, req, req_size, &done, h->event, EVTLOG_IO_TIMEOUT_MS );
    free( req );
    if (err)
    {
        evtlog_disconnect_locked( h );
        return err;
    }
    if (done != req_size)
    {
        evtlog_disconnect_locked( h );
        return ERROR_WRITE_FAULT;
    }

    if (!(reply = malloc( cap )))
    {
        evtlog_disconnect_locked( h );
        return ERROR_OUTOFMEMORY;
    }
    err = wex_pipe_io( h->pipe, FALSE, reply, cap, &done, h->event, EVTLOG_IO_TIMEOUT_MS );
    if (err == ERROR_MORE_DATA)
    {
        BYTE *grown;

        if (!PeekNamedPipe( h->pipe, NULL, 0, NULL, NULL, &left ) ||
            !left || done + left > WEX_EVTLOG_MAX_MSG)
        {
            free( reply );
            evtlog_disconnect_locked( h );
            return ERROR_BAD_LENGTH;
        }
        if (!(grown = realloc( reply, done + left )))
        {
            free( reply );
            evtlog_disconnect_locked( h );
            return ERROR_OUTOFMEMORY;
        }
        reply = grown;
        err = wex_pipe_io( h->pipe, FALSE, reply + done, left, &more, h->event, EVTLOG_IO_TIMEOUT_MS );
        done += more;
    }
    if (err || done < sizeof(*out_hdr))
    {
        free( reply );
        evtlog_disconnect_locked( h );
        return err ? err : ERROR_READ_FAULT;
    }

    memcpy( out_hdr, reply, sizeof(*out_hdr) );
    if (out_hdr->magic != WEX_EVTLOG_MAGIC || out_hdr->version != WEX_EVTLOG_VERSION ||
        out_hdr->size != done)
    {
        free( reply );
        evtlog_disconnect_locked( h );
        return ERROR_INVALID_DATA;
    }
    if (out_body && out_body_size && done > sizeof(*out_hdr))
    {
        DWORD bsize = done - sizeof(*out_hdr);
        BYTE *b = malloc( bsize );
        if (!b)
        {
            free( reply );
            evtlog_disconnect_locked( h );
            return ERROR_OUTOFMEMORY;
        }
        memcpy( b, reply + sizeof(*out_hdr), bsize );
        *out_body = b;
        *out_body_size = bsize;
    }
    free( reply );
    return ERROR_SUCCESS;
}

static DWORD evtlog_connect_locked( struct evtlog_client_handle *h )
{
    struct wex_evtlog_open open_req;
    struct wex_evtlog_header reply;
    DWORD name_size = (lstrlenW( h->name ) + 1) * sizeof(WCHAR), err;
    BYTE *body;

    if (h->pipe != INVALID_HANDLE_VALUE && h->svc_handle) return ERROR_SUCCESS;
    evtlog_disconnect_locked( h );

    h->pipe = wex_pipe_connect( WEX_EVTLOG_PIPE, EVTLOG_CONNECT_TIMEOUT_MS );
    if (h->pipe == INVALID_HANDLE_VALUE)
        return GetLastError();

    open_req.flags = h->flags;
    open_req.name_size = name_size;
    if (!(body = malloc( sizeof(open_req) + name_size )))
    {
        evtlog_disconnect_locked( h );
        return ERROR_OUTOFMEMORY;
    }
    memcpy( body, &open_req, sizeof(open_req) );
    memcpy( body + sizeof(open_req), h->name, name_size );

    err = evtlog_call_locked( h, WEX_EVTLOG_OPEN, 0, 0, body, sizeof(open_req) + name_size, &reply, NULL, NULL );
    free( body );
    if (err)
    {
        evtlog_disconnect_locked( h );
        return err;
    }
    if (reply.status)
    {
        evtlog_disconnect_locked( h );
        return reply.status;
    }
    h->svc_handle = reply.handle;
    return ERROR_SUCCESS;
}

static DWORD evtlog_stream_into_file( struct evtlog_client_handle *h, HANDLE file, DWORD *next,
                                      DWORD *records, DWORD *last )
{
    struct wex_evtlog_header reply;
    DWORD err, written;

    for (;;)
    {
        BYTE *buf = NULL;
        DWORD size = 0, pos = 0;

        err = evtlog_call_locked( h, WEX_EVTLOG_STREAM, *next, 0, NULL, 0, &reply, &buf, &size );
        if (err) { free( buf ); return err; }
        if (reply.status)
        {
            free( buf );
            return reply.status == ERROR_HANDLE_EOF ? ERROR_SUCCESS : reply.status;
        }
        while (pos + sizeof(EVENTLOGRECORD) <= size)
        {
            const EVENTLOGRECORD *rec = (const EVENTLOGRECORD *)(buf + pos);
            DWORD trailer[2];

            if (rec->Length < sizeof(*rec) || rec->Length > size - pos) break;
            trailer[0] = RtlComputeCrc32( 0, buf + pos, rec->Length );
            trailer[1] = rec->RecordNumber;
            if (!WriteFile( file, buf + pos, rec->Length, &written, NULL ) ||
                !WriteFile( file, trailer, sizeof(trailer), &written, NULL ))
            {
                err = GetLastError();
                free( buf );
                return err;
            }
            *last = rec->RecordNumber;
            pos += rec->Length;
            (*records)++;
        }
        free( buf );
        *next = reply.arg[0];
    }
}

static DWORD evtlog_backup_and_clear_locked( struct evtlog_client_handle *h, LPCWSTR backup_file, BOOL clear )
{
    struct evtlog_file_header fh;
    struct wex_evtlog_header reply;
    DWORD next = 0, records = 0, last = 0, retries = 0, written, err;
    HANDLE file;

    if (backup_file)
    {
        if (GetFileAttributesW( backup_file ) != INVALID_FILE_ATTRIBUTES)
            return ERROR_ALREADY_EXISTS;

        file = CreateFileW( backup_file, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL );
        if (file == INVALID_HANDLE_VALUE) return GetLastError();

        memset( &fh, 0, sizeof(fh) );
        memcpy( fh.magic, "WXEVLOG1", 8 );
        fh.version = 1;
        if (!WriteFile( file, &fh, sizeof(fh), &written, NULL ))
        {
            err = GetLastError();
            CloseHandle( file );
            DeleteFileW( backup_file );
            return err;
        }

        err = evtlog_stream_into_file( h, file, &next, &records, &last );
        {
            BOOL keep_on_err = FALSE;
            if (!err && clear)
            {
                for (;;)
                {
                    err = evtlog_call_locked( h, WEX_EVTLOG_CLEAR, retries >= EVTLOG_CLEAR_MAX_RETRIES ? 2 : 1,
                                              last, NULL, 0, &reply, NULL, NULL );
                    if (err)
                    {
                        /* Clear was sent and only the reply was lost: the log may already be empty. */
                        keep_on_err = TRUE;
                        break;
                    }
                    if (reply.status != ERROR_RETRY)
                    {
                        err = reply.status;
                        break;
                    }
                    retries++;
                    err = evtlog_stream_into_file( h, file, &next, &records, &last );
                    if (err) break;
                }
            }
            CloseHandle( file );
            if (err && !keep_on_err) DeleteFileW( backup_file );
            return err;
        }
    }

    err = evtlog_call_locked( h, WEX_EVTLOG_CLEAR, 0, 0, NULL, 0, &reply, NULL, NULL );
    return err ? err : reply.status;
}

static void evtlog_trace_strings( WORD wType, WORD wNumStrings, LPCWSTR *lpStrings )
{
    UINT i;

    if (wNumStrings == 0 || !lpStrings) return;
    for (i = 0; i < wNumStrings; i++)
    {
        const WCHAR *line = lpStrings[i];

        if (!line) continue;
        while (*line)
        {
            const WCHAR *next = wcschr( line, '\n' );

            if (next) ++next;
            else next = line + wcslen( line );

            switch (wType)
            {
            case EVENTLOG_ERROR_TYPE:
                ERR_(eventlog)("%s\n", debugstr_wn(line, next - line));
                break;
            case EVENTLOG_WARNING_TYPE:
                WARN_(eventlog)("%s\n", debugstr_wn(line, next - line));
                break;
            default:
                TRACE_(eventlog)("%s\n", debugstr_wn(line, next - line));
                break;
            }

            line = next;
        }
    }
}

static DWORD convert_records_w_to_a( const BYTE *in_buf, DWORD in_size, BYTE *out_buf, DWORD out_cap,
                                     DWORD *out_read, DWORD *out_needed, DWORD *in_consumed )
{
    DWORD in_pos = 0, out_pos = 0;

    *out_read = 0;
    *out_needed = 0;
    *in_consumed = 0;
    while (in_pos + sizeof(EVENTLOGRECORD) <= in_size)
    {
        const EVENTLOGRECORD *recW = (const EVENTLOGRECORD *)(in_buf + in_pos);
        const WCHAR *srcW, *compW, *strW;
        DWORD src_len, comp_len, str_bytes = 0, sid_len = recW->UserSidLength, data_len = recW->DataLength;
        DWORD total, align_pad, i, off;
        char *srcA, *compA, *strA = NULL;
        EVENTLOGRECORD *recA;

        if (recW->Length < sizeof(*recW) || recW->Length > in_size - in_pos) break;
        srcW = (const WCHAR *)(recW + 1);
        compW = srcW + wcslen( srcW ) + 1;
        src_len = WideCharToMultiByte( CP_ACP, 0, srcW, -1, NULL, 0, NULL, NULL );
        comp_len = WideCharToMultiByte( CP_ACP, 0, compW, -1, NULL, 0, NULL, NULL );
        if (recW->NumStrings && recW->StringOffset < recW->Length)
        {
            const WCHAR *p = (const WCHAR *)(in_buf + in_pos + recW->StringOffset);
            for (i = 0; i < recW->NumStrings; i++)
            {
                int l = WideCharToMultiByte( CP_ACP, 0, p, -1, NULL, 0, NULL, NULL );
                str_bytes += l;
                p += wcslen( p ) + 1;
            }
        }
        off = sizeof(EVENTLOGRECORD) + src_len + comp_len;
        off = (off + 7) & ~7;
        total = off + sid_len + str_bytes + data_len + sizeof(DWORD);
        align_pad = (4 - (total & 3)) & 3;
        total += align_pad;

        if (out_pos + total > out_cap)
        {
            if (!out_pos)
            {
                *out_needed = total;
                return ERROR_INSUFFICIENT_BUFFER;
            }
            break;
        }

        recA = (EVENTLOGRECORD *)(out_buf + out_pos);
        memcpy( recA, recW, sizeof(*recA) );
        recA->Length = total;
        srcA = (char *)(recA + 1);
        WideCharToMultiByte( CP_ACP, 0, srcW, -1, srcA, src_len, NULL, NULL );
        compA = srcA + src_len;
        WideCharToMultiByte( CP_ACP, 0, compW, -1, compA, comp_len, NULL, NULL );
        memset( compA + comp_len, 0, off - (sizeof(EVENTLOGRECORD) + src_len + comp_len) );
        recA->UserSidOffset = off;
        if (sid_len && recW->UserSidOffset + sid_len <= recW->Length)
            memcpy( out_buf + out_pos + off, in_buf + in_pos + recW->UserSidOffset, sid_len );
        off += sid_len;
        recA->StringOffset = off;
        if (recW->NumStrings && recW->StringOffset < recW->Length)
        {
            strW = (const WCHAR *)(in_buf + in_pos + recW->StringOffset);
            strA = (char *)(out_buf + out_pos + off);
            for (i = 0; i < recW->NumStrings; i++)
            {
                int l = WideCharToMultiByte( CP_ACP, 0, strW, -1, strA, str_bytes, NULL, NULL );
                strA += l;
                str_bytes -= l;
                off += l;
                strW += wcslen( strW ) + 1;
            }
        }
        recA->DataOffset = off;
        if (data_len && recW->DataOffset + data_len <= recW->Length)
            memcpy( out_buf + out_pos + off, in_buf + in_pos + recW->DataOffset, data_len );
        off += data_len;
        if (align_pad) memset( out_buf + out_pos + off, 0, align_pad );
        *(DWORD *)(out_buf + out_pos + total - sizeof(DWORD)) = total;

        out_pos += total;
        in_pos += recW->Length;
    }
    *out_read = out_pos;
    *in_consumed = in_pos;
    return out_pos ? ERROR_SUCCESS : ERROR_HANDLE_EOF;
}

/******************************************************************************
 * BackupEventLogA [ADVAPI32.@]
 *
 * Saves the event log to a backup file.
 *
 * PARAMS
 *  hEventLog        [I] Handle to event log to backup.
 *  lpBackupFileName [I] Name of the backup file.
 *
 * RETURNS
 *  Success: nonzero. File lpBackupFileName will contain the contents of
 *           hEvenLog.
 *  Failure: zero.
 */
BOOL WINAPI BackupEventLogA( HANDLE hEventLog, LPCSTR lpBackupFileName )
{
    LPWSTR backupW;
    BOOL ret;

    backupW = strdupAW(lpBackupFileName);
    ret = BackupEventLogW(hEventLog, backupW);
    free(backupW);

    return ret;
}

/******************************************************************************
 * BackupEventLogW [ADVAPI32.@]
 *
 * See BackupEventLogA.
 */
BOOL WINAPI BackupEventLogW( HANDLE hEventLog, LPCWSTR lpBackupFileName )
{
    struct evtlog_client_handle *h;
    DWORD err;

    TRACE("(%p,%s)\n", hEventLog, debugstr_w(lpBackupFileName));

    if (!lpBackupFileName)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    if (!(h = evtlog_lock_handle( hEventLog )) || h->backup)
    {
        if (h) LeaveCriticalSection( &h->cs );
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }

    if (h->stub)
    {
        LeaveCriticalSection( &h->cs );
        if (GetFileAttributesW(lpBackupFileName) != INVALID_FILE_ATTRIBUTES)
        {
            SetLastError(ERROR_ALREADY_EXISTS);
            return FALSE;
        }
        return TRUE;
    }

    if ((err = evtlog_connect_locked( h )))
    {
        LeaveCriticalSection( &h->cs );
        SetLastError( err == ERROR_FILE_NOT_FOUND ? RPC_S_SERVER_UNAVAILABLE : err );
        return FALSE;
    }
    err = evtlog_backup_and_clear_locked( h, lpBackupFileName, FALSE );
    LeaveCriticalSection( &h->cs );
    if (err)
    {
        SetLastError( err );
        return FALSE;
    }
    return TRUE;
}

/******************************************************************************
 * ClearEventLogA [ADVAPI32.@]
 *
 * Clears the event log and optionally saves the log to a backup file.
 *
 * PARAMS
 *  hEvenLog         [I] Handle to event log to clear.
 *  lpBackupFileName [I] Name of the backup file.
 *
 * RETURNS
 *  Success: nonzero. if lpBackupFileName != NULL, lpBackupFileName will 
 *           contain the contents of hEvenLog and the log will be cleared.
 *  Failure: zero. Fails if the event log is empty or if lpBackupFileName
 *           exists.
 */
BOOL WINAPI ClearEventLogA( HANDLE hEventLog, LPCSTR lpBackupFileName )
{
    LPWSTR backupW;
    BOOL ret;

    backupW = strdupAW(lpBackupFileName);
    ret = ClearEventLogW(hEventLog, backupW);
    free(backupW);

    return ret;
}

/******************************************************************************
 * ClearEventLogW [ADVAPI32.@]
 *
 * See ClearEventLogA.
 */
BOOL WINAPI ClearEventLogW( HANDLE hEventLog, LPCWSTR lpBackupFileName )
{
    struct evtlog_client_handle *h;
    DWORD err;

    TRACE("(%p,%s)\n", hEventLog, debugstr_w(lpBackupFileName));

    if (!(h = evtlog_lock_handle( hEventLog )) || h->backup)
    {
        if (h) LeaveCriticalSection( &h->cs );
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }

    if (h->stub)
    {
        LeaveCriticalSection( &h->cs );
        return TRUE;
    }

    if ((err = evtlog_connect_locked( h )))
    {
        LeaveCriticalSection( &h->cs );
        SetLastError( err == ERROR_FILE_NOT_FOUND ? RPC_S_SERVER_UNAVAILABLE : err );
        return FALSE;
    }
    err = evtlog_backup_and_clear_locked( h, lpBackupFileName, TRUE );
    LeaveCriticalSection( &h->cs );
    if (err)
    {
        SetLastError( err );
        return FALSE;
    }
    return TRUE;
}

/******************************************************************************
 * CloseEventLog [ADVAPI32.@]
 *
 * Closes a read handle to the event log.
 *
 * PARAMS
 *  hEventLog [I/O] Handle of the event log to close.
 *
 * RETURNS
 *  Success: nonzero
 *  Failure: zero
 */
BOOL WINAPI CloseEventLog( HANDLE hEventLog )
{
    struct evtlog_client_handle *h;
    struct wex_evtlog_header reply;

    TRACE("(%p)\n", hEventLog);

    if (!(h = evtlog_lock_handle( hEventLog )))
    {
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }

    if (!h->stub && h->pipe != INVALID_HANDLE_VALUE && h->svc_handle)
        evtlog_call_locked( h, WEX_EVTLOG_CLOSE, 0, 0, NULL, 0, &reply, NULL, NULL );

    evtlog_free_handle( h );
    return TRUE;
}

/******************************************************************************
 * FlushTraceA [ADVAPI32.@]
 */
ULONG WINAPI FlushTraceA ( TRACEHANDLE hSession, LPCSTR SessionName, PEVENT_TRACE_PROPERTIES Properties )
{
    return ControlTraceA( hSession, SessionName, Properties, EVENT_TRACE_CONTROL_FLUSH );
}

/******************************************************************************
 * FlushTraceW [ADVAPI32.@]
 */
ULONG WINAPI FlushTraceW ( TRACEHANDLE hSession, LPCWSTR SessionName, PEVENT_TRACE_PROPERTIES Properties )
{
    return ControlTraceW( hSession, SessionName, Properties, EVENT_TRACE_CONTROL_FLUSH );
}


/******************************************************************************
 * DeregisterEventSource [ADVAPI32.@]
 * 
 * Closes a write handle to an event log
 *
 * PARAMS
 *  hEventLog [I/O] Handle of the event log.
 *
 * RETURNS
 *  Success: nonzero
 *  Failure: zero
 */
BOOL WINAPI DeregisterEventSource( HANDLE hEventLog )
{
    TRACE("(%p)\n", hEventLog);
    return CloseEventLog( hEventLog );
}

/******************************************************************************
 * EnableTraceEx [ADVAPI32.@]
 */
ULONG WINAPI EnableTraceEx( LPCGUID provider, LPCGUID source, TRACEHANDLE hSession, ULONG enable,
                            UCHAR level, ULONGLONG anykeyword, ULONGLONG allkeyword, ULONG enableprop,
                            PEVENT_FILTER_DESCRIPTOR filterdesc )
{
    FIXME("(%s, %s, %s, %lu, %u, %s, %s, %lu, %p): stub\n", debugstr_guid(provider),
            debugstr_guid(source), wine_dbgstr_longlong(hSession), enable, level,
            wine_dbgstr_longlong(anykeyword), wine_dbgstr_longlong(allkeyword),
            enableprop, filterdesc);

    return ERROR_SUCCESS;
}

/******************************************************************************
 * EnableTrace [ADVAPI32.@]
 */
ULONG WINAPI EnableTrace( ULONG enable, ULONG flag, ULONG level, LPCGUID guid, TRACEHANDLE hSession )
{
    FIXME("(%ld, 0x%lx, %ld, %s, %s): stub\n", enable, flag, level,
            debugstr_guid(guid), wine_dbgstr_longlong(hSession));

    return ERROR_SUCCESS;
}

/******************************************************************************
 * GetEventLogInformation [ADVAPI32.@]
 *
 * Retrieve some information about an event log.
 *
 * PARAMS
 *  hEventLog      [I]   Handle to an open event log.
 *  dwInfoLevel    [I]   Level of information (only EVENTLOG_FULL_INFO)
 *  lpBuffer       [I/O] The buffer for the returned information
 *  cbBufSize      [I]   The size of the buffer
 *  pcbBytesNeeded [O]   The needed bytes to hold the information
 *
 * RETURNS
 *  Success: TRUE. lpBuffer will hold the information and pcbBytesNeeded shows
 *           the needed buffer size.
 *  Failure: FALSE.
 */
BOOL WINAPI GetEventLogInformation( HANDLE hEventLog, DWORD dwInfoLevel, LPVOID lpBuffer, DWORD cbBufSize, LPDWORD pcbBytesNeeded)
{
    struct evtlog_client_handle *h;
    struct wex_evtlog_header reply;
    BYTE *body = NULL;
    DWORD body_size = 0, needed, err;

    TRACE("(%p, %ld, %p, %ld, %p)\n", hEventLog, dwInfoLevel, lpBuffer, cbBufSize, pcbBytesNeeded);

    if (dwInfoLevel != EVENTLOG_FULL_INFO && dwInfoLevel != WEX_EVTLOG_INFORMATION_LEVEL)
    {
        SetLastError(ERROR_INVALID_LEVEL);
        return FALSE;
    }

    if (!(h = evtlog_lock_handle( hEventLog )))
    {
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }

    if (!lpBuffer || !pcbBytesNeeded)
    {
        LeaveCriticalSection( &h->cs );
        SetLastError(RPC_X_NULL_REF_POINTER);
        return FALSE;
    }

    needed = dwInfoLevel == EVENTLOG_FULL_INFO ? sizeof(EVENTLOG_FULL_INFORMATION)
                                               : sizeof(struct wex_evtlog_information);
    *pcbBytesNeeded = needed;
    if (cbBufSize < needed)
    {
        LeaveCriticalSection( &h->cs );
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }

    if (h->stub)
    {
        LeaveCriticalSection( &h->cs );
        if (dwInfoLevel == EVENTLOG_FULL_INFO)
            ((EVENTLOG_FULL_INFORMATION *)lpBuffer)->dwFull = 0;
        else
            memset( lpBuffer, 0, sizeof(struct wex_evtlog_information) );
        return TRUE;
    }

    if ((err = evtlog_connect_locked( h )) ||
        (err = evtlog_call_locked( h, WEX_EVTLOG_INFO, 0, 0, NULL, 0, &reply, &body, &body_size )))
    {
        free( body );
        LeaveCriticalSection( &h->cs );
        SetLastError( err == ERROR_FILE_NOT_FOUND ? RPC_S_SERVER_UNAVAILABLE : err );
        return FALSE;
    }
    LeaveCriticalSection( &h->cs );
    if (reply.status)
    {
        free( body );
        SetLastError( reply.status );
        return FALSE;
    }
    if (dwInfoLevel == EVENTLOG_FULL_INFO)
        ((EVENTLOG_FULL_INFORMATION *)lpBuffer)->dwFull = reply.arg[0];
    else if (body && body_size >= sizeof(struct wex_evtlog_information))
        memcpy( lpBuffer, body, sizeof(struct wex_evtlog_information) );
    else
    {
        free( body );
        SetLastError( ERROR_INVALID_DATA );
        return FALSE;
    }
    free( body );
    return TRUE;
}

/******************************************************************************
 * GetNumberOfEventLogRecords [ADVAPI32.@]
 *
 * Retrieves the number of records in an event log.
 *
 * PARAMS
 *  hEventLog       [I] Handle to an open event log.
 *  NumberOfRecords [O] Number of records in the log.
 *
 * RETURNS
 *  Success: nonzero. NumberOfRecords will contain the number of records in
 *           the log.
 *  Failure: zero
 */
BOOL WINAPI GetNumberOfEventLogRecords( HANDLE hEventLog, PDWORD NumberOfRecords )
{
    struct evtlog_client_handle *h;
    struct wex_evtlog_header reply;
    DWORD err;

    TRACE("(%p,%p)\n", hEventLog, NumberOfRecords);

    if (!NumberOfRecords)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    if (!(h = evtlog_lock_handle( hEventLog )))
    {
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }

    if (h->stub)
    {
        LeaveCriticalSection( &h->cs );
        *NumberOfRecords = 0;
        return TRUE;
    }

    if ((err = evtlog_connect_locked( h )) ||
        (err = evtlog_call_locked( h, WEX_EVTLOG_COUNT, 0, 0, NULL, 0, &reply, NULL, NULL )))
    {
        LeaveCriticalSection( &h->cs );
        SetLastError( err == ERROR_FILE_NOT_FOUND ? RPC_S_SERVER_UNAVAILABLE : err );
        return FALSE;
    }
    LeaveCriticalSection( &h->cs );
    if (reply.status)
    {
        SetLastError( reply.status );
        return FALSE;
    }
    *NumberOfRecords = reply.arg[0];
    return TRUE;
}

/******************************************************************************
 * GetOldestEventLogRecord [ADVAPI32.@]
 *
 * Retrieves the absolute record number of the oldest record in an even log.
 *
 * PARAMS
 *  hEventLog    [I] Handle to an open event log.
 *  OldestRecord [O] Absolute record number of the oldest record.
 *
 * RETURNS
 *  Success: nonzero. OldestRecord contains the record number of the oldest
 *           record in the log.
 *  Failure: zero 
 */
BOOL WINAPI GetOldestEventLogRecord( HANDLE hEventLog, PDWORD OldestRecord )
{
    struct evtlog_client_handle *h;
    struct wex_evtlog_header reply;
    DWORD err;

    TRACE("(%p,%p)\n", hEventLog, OldestRecord);

    if (!OldestRecord)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    if (!(h = evtlog_lock_handle( hEventLog )))
    {
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }

    if (h->stub)
    {
        LeaveCriticalSection( &h->cs );
        *OldestRecord = 0;
        return TRUE;
    }

    if ((err = evtlog_connect_locked( h )) ||
        (err = evtlog_call_locked( h, WEX_EVTLOG_OLDEST, 0, 0, NULL, 0, &reply, NULL, NULL )))
    {
        LeaveCriticalSection( &h->cs );
        SetLastError( err == ERROR_FILE_NOT_FOUND ? RPC_S_SERVER_UNAVAILABLE : err );
        return FALSE;
    }
    LeaveCriticalSection( &h->cs );
    if (reply.status)
    {
        SetLastError( reply.status );
        return FALSE;
    }
    *OldestRecord = reply.arg[0];
    return TRUE;
}

/******************************************************************************
 * NotifyChangeEventLog [ADVAPI32.@]
 *
 * Enables an application to receive notification when an event is written
 * to an event log.
 *
 * PARAMS
 *  hEventLog [I] Handle to an event log.
 *  hEvent    [I] Handle to a manual-reset event object.
 *
 * RETURNS
 *  Success: nonzero
 *  Failure: zero
 */
BOOL WINAPI NotifyChangeEventLog( HANDLE hEventLog, HANDLE hEvent )
{
	FIXME("(%p,%p) stub\n", hEventLog, hEvent);
	return TRUE;
}

/******************************************************************************
 * OpenBackupEventLogA [ADVAPI32.@]
 *
 * Opens a handle to a backup event log.
 *
 * PARAMS
 *  lpUNCServerName [I] Universal Naming Convention name of the server on which
 *                      this will be performed.
 *  lpFileName      [I] Specifies the name of the backup file.
 *
 * RETURNS
 *  Success: Handle to the backup event log.
 *  Failure: NULL
 */
HANDLE WINAPI OpenBackupEventLogA( LPCSTR lpUNCServerName, LPCSTR lpFileName )
{
    LPWSTR uncnameW, filenameW;
    HANDLE handle;

    uncnameW = strdupAW(lpUNCServerName);
    filenameW = strdupAW(lpFileName);
    handle = OpenBackupEventLogW(uncnameW, filenameW);
    free(uncnameW);
    free(filenameW);

    return handle;
}

/******************************************************************************
 * OpenBackupEventLogW [ADVAPI32.@]
 *
 * See OpenBackupEventLogA.
 */
HANDLE WINAPI OpenBackupEventLogW( LPCWSTR lpUNCServerName, LPCWSTR lpFileName )
{
    FIXME("(%s,%s) stub\n", debugstr_w(lpUNCServerName), debugstr_w(lpFileName));

    if (!lpFileName)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return NULL;
    }

    if (lpUNCServerName && lpUNCServerName[0])
    {
        FIXME("Remote server not supported\n");
        SetLastError(RPC_S_SERVER_UNAVAILABLE);
        return NULL;
    }

    if (GetFileAttributesW(lpFileName) == INVALID_FILE_ATTRIBUTES)
    {
        SetLastError(ERROR_FILE_NOT_FOUND);
        return NULL;
    }

    {
        HANDLE f = CreateFileW( lpFileName, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                NULL, OPEN_EXISTING, 0, NULL );
        struct evtlog_file_header fh;
        DWORD got = 0;

        if (f == INVALID_HANDLE_VALUE) return NULL;
        memset( &fh, 0, sizeof(fh) );
        if (!ReadFile( f, &fh, sizeof(fh), &got, NULL ) || got < sizeof(fh) ||
            memcmp( fh.magic, "WXEVLOG1", 8 ) || fh.version != 1)
        {
            CloseHandle( f );
            SetLastError( ERROR_EVENTLOG_FILE_CORRUPT );
            return NULL;
        }
        CloseHandle( f );
    }

    {
        struct evtlog_client_handle *h = evtlog_alloc_handle( WEX_EVTLOG_OPEN_LOG, lpFileName );
        if (h) { h->stub = TRUE; h->backup = TRUE; }
        return h;
    }
}

/******************************************************************************
 * OpenEventLogA [ADVAPI32.@]
 *
 * Opens a handle to the specified event log.
 *
 * PARAMS
 *  lpUNCServerName [I] UNC name of the server on which the event log is
 *                      opened.
 *  lpSourceName    [I] Name of the log.
 *
 * RETURNS
 *  Success: Handle to an event log.
 *  Failure: NULL
 */
HANDLE WINAPI OpenEventLogA( LPCSTR uncname, LPCSTR source )
{
    LPWSTR uncnameW, sourceW;
    HANDLE handle;

    uncnameW = strdupAW(uncname);
    sourceW = strdupAW(source);
    handle = OpenEventLogW(uncnameW, sourceW);
    free(uncnameW);
    free(sourceW);

    return handle;
}

/******************************************************************************
 * OpenEventLogW [ADVAPI32.@]
 *
 * See OpenEventLogA.
 */
HANDLE WINAPI OpenEventLogW( LPCWSTR uncname, LPCWSTR source )
{
    struct evtlog_client_handle *h;
    DWORD err;

    TRACE("(%s,%s)\n", debugstr_w(uncname), debugstr_w(source));

    if (!source)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return NULL;
    }

    if (uncname && uncname[0])
    {
        FIXME("Remote server not supported\n");
        SetLastError(RPC_S_SERVER_UNAVAILABLE);
        return NULL;
    }

    if (!(h = evtlog_alloc_handle( WEX_EVTLOG_OPEN_LOG, source ))) return NULL;

    EnterCriticalSection( &h->cs );
    err = evtlog_connect_locked( h );
    LeaveCriticalSection( &h->cs );

    if (!err) return h;

    if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND)
    {
        /* A plain prefix has no EventLog service: keep the old stub behaviour. Elsewhere the service is only not there
         * yet, and a stub would then say for the handle's whole life that a log was cleared or backed up. */
        if (!wex_machine_has_session0())
        {
            h->stub = TRUE;
            return h;
        }
        err = RPC_S_SERVER_UNAVAILABLE;
    }

    EnterCriticalSection( &h->cs );
    evtlog_free_handle( h );
    SetLastError( err );
    return NULL;
}

/******************************************************************************
 * ReadEventLogA [ADVAPI32.@]
 *
 * Reads a whole number of entries from an event log.
 *
 * PARAMS
 *  hEventLog                [I] Handle of the event log to read.
 *  dwReadFlags              [I] see MSDN doc.
 *  dwRecordOffset           [I] Log-entry record number to start at.
 *  lpBuffer                 [O] Buffer for the data read.
 *  nNumberOfBytesToRead     [I] Size of lpBuffer.
 *  pnBytesRead              [O] Receives number of bytes read.
 *  pnMinNumberOfBytesNeeded [O] Receives number of bytes required for the
 *                               next log entry.
 *
 * RETURNS
 *  Success: nonzero
 *  Failure: zero
 */
BOOL WINAPI ReadEventLogA( HANDLE hEventLog, DWORD dwReadFlags, DWORD dwRecordOffset,
    LPVOID lpBuffer, DWORD nNumberOfBytesToRead, DWORD *pnBytesRead, DWORD *pnMinNumberOfBytesNeeded )
{
    struct evtlog_client_handle *h;
    struct wex_evtlog_header reply;
    DWORD dir = dwReadFlags & (EVENTLOG_FORWARDS_READ | EVENTLOG_BACKWARDS_READ);
    DWORD consumed = 0, req_size, err;

    TRACE("(%p,0x%08lx,0x%08lx,%p,0x%08lx,%p,%p)\n", hEventLog, dwReadFlags,
          dwRecordOffset, lpBuffer, nNumberOfBytesToRead, pnBytesRead, pnMinNumberOfBytesNeeded);

    if (!(h = evtlog_lock_handle( hEventLog )))
    {
        SetLastError( ERROR_INVALID_HANDLE );
        return FALSE;
    }
    if (h->stub)
    {
        LeaveCriticalSection( &h->cs );
        SetLastError( ERROR_HANDLE_EOF );
        return FALSE;
    }
    if (!lpBuffer || !pnBytesRead || !pnMinNumberOfBytesNeeded)
    {
        LeaveCriticalSection( &h->cs );
        SetLastError( ERROR_INVALID_PARAMETER );
        return FALSE;
    }
    *pnBytesRead = 0;
    *pnMinNumberOfBytesNeeded = 0;

    if (dwReadFlags & EVENTLOG_SEEK_READ || (h->pending_w && h->pending_w_dir != dir))
    {
        free( h->pending_w );
        h->pending_w = NULL;
        h->pending_w_size = h->pending_w_pos = 0;
    }

    if (!h->pending_w)
    {
        BYTE *body = NULL;
        DWORD body_size = 0;

        req_size = min( max( nNumberOfBytesToRead * 2, 4096 ), WEX_EVTLOG_MAX_READ );
        if ((err = evtlog_connect_locked( h )) ||
            (err = evtlog_call_locked( h, WEX_EVTLOG_READ, dwReadFlags, dwRecordOffset,
                                       &req_size, sizeof(req_size), &reply, &body, &body_size )))
        {
            free( body );
            LeaveCriticalSection( &h->cs );
            SetLastError( err == ERROR_FILE_NOT_FOUND ? RPC_S_SERVER_UNAVAILABLE : err );
            return FALSE;
        }
        if (reply.status == ERROR_INSUFFICIENT_BUFFER && reply.arg[0] > req_size && reply.arg[0] <= WEX_EVTLOG_MAX_READ)
        {
            req_size = reply.arg[0];
            free( body );
            body = NULL;
            body_size = 0;
            if ((err = evtlog_call_locked( h, WEX_EVTLOG_READ, dwReadFlags, dwRecordOffset,
                                           &req_size, sizeof(req_size), &reply, &body, &body_size )))
            {
                free( body );
                LeaveCriticalSection( &h->cs );
                SetLastError( err );
                return FALSE;
            }
        }
        if (reply.status)
        {
            if (reply.status == ERROR_INSUFFICIENT_BUFFER)
                *pnMinNumberOfBytesNeeded = reply.arg[0];
            free( body );
            LeaveCriticalSection( &h->cs );
            SetLastError( reply.status );
            return FALSE;
        }
        h->pending_w = body;
        h->pending_w_size = body_size;
        h->pending_w_pos = 0;
        h->pending_w_dir = dir;
    }

    err = convert_records_w_to_a( h->pending_w + h->pending_w_pos, h->pending_w_size - h->pending_w_pos,
                                  lpBuffer, nNumberOfBytesToRead, pnBytesRead, pnMinNumberOfBytesNeeded, &consumed );
    if (!err)
    {
        h->pending_w_pos += consumed;
        if (h->pending_w_pos >= h->pending_w_size)
        {
            free( h->pending_w );
            h->pending_w = NULL;
            h->pending_w_size = h->pending_w_pos = 0;
        }
    }
    LeaveCriticalSection( &h->cs );
    if (err)
    {
        SetLastError( err );
        return FALSE;
    }
    return TRUE;
}

/******************************************************************************
 * ReadEventLogW [ADVAPI32.@]
 *
 * See ReadEventLogA.
 */
BOOL WINAPI ReadEventLogW( HANDLE hEventLog, DWORD dwReadFlags, DWORD dwRecordOffset,
    LPVOID lpBuffer, DWORD nNumberOfBytesToRead, DWORD *pnBytesRead, DWORD *pnMinNumberOfBytesNeeded )
{
    struct evtlog_client_handle *h;
    struct wex_evtlog_header reply;
    BYTE *body = NULL;
    DWORD body_size = 0, req_size, err;

    TRACE("(%p,0x%08lx,0x%08lx,%p,0x%08lx,%p,%p)\n", hEventLog, dwReadFlags,
          dwRecordOffset, lpBuffer, nNumberOfBytesToRead, pnBytesRead, pnMinNumberOfBytesNeeded);

    if (!(h = evtlog_lock_handle( hEventLog )))
    {
        SetLastError( ERROR_INVALID_HANDLE );
        return FALSE;
    }
    if (h->stub)
    {
        LeaveCriticalSection( &h->cs );
        SetLastError( ERROR_HANDLE_EOF );
        return FALSE;
    }
    if (!lpBuffer || !pnBytesRead || !pnMinNumberOfBytesNeeded)
    {
        LeaveCriticalSection( &h->cs );
        SetLastError( ERROR_INVALID_PARAMETER );
        return FALSE;
    }
    *pnBytesRead = 0;
    *pnMinNumberOfBytesNeeded = 0;
    req_size = min( nNumberOfBytesToRead, WEX_EVTLOG_MAX_READ );

    free( h->pending_w );
    h->pending_w = NULL;
    h->pending_w_size = h->pending_w_pos = 0;

    if ((err = evtlog_connect_locked( h )) ||
        (err = evtlog_call_locked( h, WEX_EVTLOG_READ, dwReadFlags, dwRecordOffset,
                                   &req_size, sizeof(req_size), &reply, &body, &body_size )))
    {
        free( body );
        LeaveCriticalSection( &h->cs );
        SetLastError( err == ERROR_FILE_NOT_FOUND ? RPC_S_SERVER_UNAVAILABLE : err );
        return FALSE;
    }
    LeaveCriticalSection( &h->cs );
    if (reply.status)
    {
        if (reply.status == ERROR_INSUFFICIENT_BUFFER)
            *pnMinNumberOfBytesNeeded = reply.arg[0];
        free( body );
        SetLastError( reply.status );
        return FALSE;
    }
    if (body_size > nNumberOfBytesToRead)
    {
        *pnMinNumberOfBytesNeeded = body_size;
        free( body );
        SetLastError( ERROR_INSUFFICIENT_BUFFER );
        return FALSE;
    }
    if (body && body_size) memcpy( lpBuffer, body, body_size );
    *pnBytesRead = body_size;
    free( body );
    return TRUE;
}

/******************************************************************************
 * RegisterEventSourceA [ADVAPI32.@]
 *
 * Returns a registered handle to an event log.
 *
 * PARAMS
 *  lpUNCServerName [I] UNC name of the source server.
 *  lpSourceName    [I] Specifies the name of the event source to retrieve.
 *
 * RETURNS
 *  Success: Handle to the event log.
 *  Failure: NULL. Returns ERROR_INVALID_HANDLE if lpSourceName specifies the
 *           Security event log.
 */
HANDLE WINAPI RegisterEventSourceA( LPCSTR lpUNCServerName, LPCSTR lpSourceName )
{
    UNICODE_STRING lpUNCServerNameW;
    UNICODE_STRING lpSourceNameW;
    HANDLE ret;

    FIXME("(%s,%s): stub\n", debugstr_a(lpUNCServerName), debugstr_a(lpSourceName));

    RtlCreateUnicodeStringFromAsciiz(&lpUNCServerNameW, lpUNCServerName);
    RtlCreateUnicodeStringFromAsciiz(&lpSourceNameW, lpSourceName);
    ret = RegisterEventSourceW(lpUNCServerNameW.Buffer,lpSourceNameW.Buffer);
    RtlFreeUnicodeString (&lpUNCServerNameW);
    RtlFreeUnicodeString (&lpSourceNameW);
    return ret;
}

/******************************************************************************
 * RegisterEventSourceW [ADVAPI32.@]
 *
 * See RegisterEventSourceA.
 */
HANDLE WINAPI RegisterEventSourceW( LPCWSTR lpUNCServerName, LPCWSTR lpSourceName )
{
    struct evtlog_client_handle *h;

    TRACE("(%s,%s)\n", debugstr_w(lpUNCServerName), debugstr_w(lpSourceName));

    if (lpUNCServerName && lpUNCServerName[0])
    {
        FIXME("Remote server not supported\n");
        SetLastError( RPC_S_SERVER_UNAVAILABLE );
        return NULL;
    }
    if (!lpSourceName || !lpSourceName[0])
    {
        SetLastError( ERROR_INVALID_PARAMETER );
        return NULL;
    }

    /* Connected lazily on ReportEventW so callers started before the service still log once it is up. */
    if (!(h = evtlog_alloc_handle( WEX_EVTLOG_OPEN_SOURCE, lpSourceName ))) return NULL;
    return h;
}

/******************************************************************************
 * ReportEventA [ADVAPI32.@]
 *
 * Writes an entry at the end of an event log.
 *
 * PARAMS
 *  hEventLog   [I] Handle of an event log.
 *  wType       [I] See MSDN doc.
 *  wCategory   [I] Event category.
 *  dwEventID   [I] Event identifier.
 *  lpUserSid   [I] Current user's security identifier.
 *  wNumStrings [I] Number of insert strings in lpStrings.
 *  dwDataSize  [I] Size of event-specific raw data to write.
 *  lpStrings   [I] Buffer containing an array of string to be merged.
 *  lpRawData   [I] Buffer containing the binary data.
 *
 * RETURNS
 *  Success: nonzero. Entry was written to the log.
 *  Failure: zero.
 *
 * NOTES
 *  The ReportEvent function adds the time, the entry's length, and the
 *  offsets before storing the entry in the log. If lpUserSid != NULL, the
 *  username is also logged.
 */
BOOL WINAPI ReportEventA ( HANDLE hEventLog, WORD wType, WORD wCategory, DWORD dwEventID,
    PSID lpUserSid, WORD wNumStrings, DWORD dwDataSize, LPCSTR *lpStrings, LPVOID lpRawData)
{
    LPWSTR *wideStrArray = NULL;
    UNICODE_STRING str;
    UINT i;
    BOOL ret;

    TRACE("(%p,0x%04x,0x%04x,0x%08lx,%p,0x%04x,0x%08lx,%p,%p)\n", hEventLog,
          wType, wCategory, dwEventID, lpUserSid, wNumStrings, dwDataSize, lpStrings, lpRawData);

    if (wNumStrings && lpStrings)
    {
        if (wNumStrings > WEX_EVTLOG_MAX_STRINGS)
        {
            SetLastError( ERROR_INVALID_PARAMETER );
            return FALSE;
        }
        wideStrArray = calloc( wNumStrings, sizeof(WCHAR *) );
        if (!wideStrArray)
        {
            SetLastError( ERROR_OUTOFMEMORY );
            return FALSE;
        }
        for (i = 0; i < wNumStrings; i++)
        {
            if (lpStrings[i])
            {
                RtlCreateUnicodeStringFromAsciiz( &str, lpStrings[i] );
                wideStrArray[i] = str.Buffer;
            }
        }
    }
    ret = ReportEventW( hEventLog, wType, wCategory, dwEventID, lpUserSid,
                        wNumStrings, dwDataSize, (LPCWSTR *)wideStrArray, lpRawData );
    if (wideStrArray)
    {
        for (i = 0; i < wNumStrings; i++)
        {
            if (wideStrArray[i])
            {
                str.Buffer = wideStrArray[i];
                RtlFreeUnicodeString( &str );
            }
        }
        free( wideStrArray );
    }
    return ret;
}

/******************************************************************************
 * ReportEventW [ADVAPI32.@]
 *
 * See ReportEventA.
 */
BOOL WINAPI ReportEventW( HANDLE hEventLog, WORD wType, WORD wCategory, DWORD dwEventID,
    PSID lpUserSid, WORD wNumStrings, DWORD dwDataSize, LPCWSTR *lpStrings, LPVOID lpRawData )
{
    struct evtlog_client_handle *h;
    struct wex_evtlog_report rep;
    struct wex_evtlog_header reply;
    DWORD sid_size = 0, strings_size = 0, body_size, pos, err;
    BYTE *body;
    UINT i;

    TRACE("(%p,0x%04x,0x%04x,0x%08lx,%p,0x%04x,0x%08lx,%p,%p)\n", hEventLog,
          wType, wCategory, dwEventID, lpUserSid, wNumStrings, dwDataSize, lpStrings, lpRawData);

    if (!(h = evtlog_lock_handle( hEventLog )) || h->backup)
    {
        if (h) LeaveCriticalSection( &h->cs );
        SetLastError( ERROR_INVALID_HANDLE );
        return FALSE;
    }

    if (h->stub)
    {
        LeaveCriticalSection( &h->cs );
        return TRUE;
    }

    if (wNumStrings > WEX_EVTLOG_MAX_STRINGS || dwDataSize > WEX_EVTLOG_MAX_RECORD)
    {
        LeaveCriticalSection( &h->cs );
        SetLastError( ERROR_INVALID_PARAMETER );
        return FALSE;
    }
    evtlog_trace_strings( wType, wNumStrings, lpStrings );
    if (lpUserSid)
    {
        if (!IsValidSid( lpUserSid ) || (sid_size = GetLengthSid( lpUserSid )) > WEX_EVTLOG_MAX_SID)
        {
            LeaveCriticalSection( &h->cs );
            SetLastError( ERROR_INVALID_PARAMETER );
            return FALSE;
        }
    }
    if (wNumStrings && lpStrings)
    {
        for (i = 0; i < wNumStrings; i++)
        {
            size_t len = lpStrings[i] ? wcslen( lpStrings[i] ) : 0;
            if (len > WEX_EVTLOG_MAX_STRING)
            {
                LeaveCriticalSection( &h->cs );
                SetLastError( ERROR_INVALID_PARAMETER );
                return FALSE;
            }
            strings_size += (len + 1) * sizeof(WCHAR);
        }
    }
    else wNumStrings = 0;

    if (dwDataSize && !lpRawData)
    {
        LeaveCriticalSection( &h->cs );
        SetLastError( ERROR_INVALID_PARAMETER );
        return FALSE;
    }

    body_size = sizeof(rep) + sid_size + strings_size + dwDataSize;
    if (sizeof(struct wex_evtlog_header) + body_size > WEX_EVTLOG_MAX_MSG ||
        body_size > WEX_EVTLOG_MAX_RECORD)
    {
        LeaveCriticalSection( &h->cs );
        SetLastError( ERROR_INVALID_PARAMETER );
        return FALSE;
    }

    if ((err = evtlog_connect_locked( h )))
    {
        LeaveCriticalSection( &h->cs );
        /* Design: ReportEvent succeeds silently while the service cannot be reached; next call reconnects. */
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND || err == ERROR_PIPE_BUSY ||
            err == RPC_S_SERVER_UNAVAILABLE)
            return TRUE;
        SetLastError( err );
        return FALSE;
    }

    rep.type         = wType;
    rep.category     = wCategory;
    rep.event_id     = dwEventID;
    rep.num_strings  = wNumStrings;
    rep.strings_size = strings_size;
    rep.data_size    = dwDataSize;
    rep.sid_size     = sid_size;

    if (!(body = malloc( body_size )))
    {
        LeaveCriticalSection( &h->cs );
        SetLastError( ERROR_OUTOFMEMORY );
        return FALSE;
    }
    memcpy( body, &rep, sizeof(rep) );
    pos = sizeof(rep);
    if (sid_size) { memcpy( body + pos, lpUserSid, sid_size ); pos += sid_size; }
    for (i = 0; i < wNumStrings; i++)
    {
        const WCHAR *s = lpStrings[i] ? lpStrings[i] : L"";
        DWORD len = (wcslen( s ) + 1) * sizeof(WCHAR);
        memcpy( body + pos, s, len );
        pos += len;
    }
    if (dwDataSize) memcpy( body + pos, lpRawData, dwDataSize );

    err = evtlog_call_locked( h, WEX_EVTLOG_REPORT, 0, 0, body, body_size, &reply, NULL, NULL );
    free( body );
    LeaveCriticalSection( &h->cs );
    if (err)
    {
        /* Dropped connection: allow the next call to reconnect. */
        if (err == ERROR_BROKEN_PIPE || err == ERROR_PIPE_NOT_CONNECTED || err == RPC_S_SERVER_UNAVAILABLE)
            return TRUE;
        SetLastError( err );
        return FALSE;
    }
    if (reply.status)
    {
        SetLastError( reply.status );
        return FALSE;
    }
    return TRUE;
}

/******************************************************************************
 * StopTraceA [ADVAPI32.@]
 *
 * See StopTraceW.
 *
 */
ULONG WINAPI StopTraceA( TRACEHANDLE session, LPCSTR session_name, PEVENT_TRACE_PROPERTIES properties )
{
    FIXME("(%s, %s, %p) stub\n", wine_dbgstr_longlong(session), debugstr_a(session_name), properties);
    return ERROR_SUCCESS;
}

/******************************************************************************
 * QueryTraceA [ADVAPI32.@]
 */
ULONG WINAPI QueryTraceA( TRACEHANDLE handle, LPCSTR sessionname, PEVENT_TRACE_PROPERTIES properties )
{
    FIXME("%s %s %p: stub\n", wine_dbgstr_longlong(handle), debugstr_a(sessionname), properties);
    return ERROR_WMI_INSTANCE_NOT_FOUND;
}

/******************************************************************************
 * QueryTraceW [ADVAPI32.@]
 */
ULONG WINAPI QueryTraceW( TRACEHANDLE handle, LPCWSTR sessionname, PEVENT_TRACE_PROPERTIES properties )
{
    FIXME("%s %s %p: stub\n", wine_dbgstr_longlong(handle), debugstr_w(sessionname), properties);
    return ERROR_CALL_NOT_IMPLEMENTED;
}

/******************************************************************************
 * OpenTraceA [ADVAPI32.@]
 */
TRACEHANDLE WINAPI OpenTraceA( PEVENT_TRACE_LOGFILEA logfile )
{
    static int once;

    if (!once++) FIXME("%p: stub\n", logfile);
    SetLastError(ERROR_ACCESS_DENIED);
    return INVALID_PROCESSTRACE_HANDLE;
}

/******************************************************************************
 * EnumerateTraceGuids [ADVAPI32.@]
 */
ULONG WINAPI EnumerateTraceGuids(PTRACE_GUID_PROPERTIES *propertiesarray,
                                 ULONG arraycount, PULONG guidcount)
{
    FIXME("%p %ld %p: stub\n", propertiesarray, arraycount, guidcount);
    return ERROR_INVALID_PARAMETER;
}

/******************************************************************************
 * EnumerateTraceGuidsEx [ADVAPI32.@]
 */
ULONG WINAPI EnumerateTraceGuidsEx(TRACE_QUERY_INFO_CLASS class, void *in, ULONG in_size, void *out, ULONG out_size,
                                   ULONG *ret_len)
{
    FIXME("%d %p %ld %p %ld %p: stub\n", class, in, in_size, out, out_size, ret_len);

    *ret_len = 0;
    return ERROR_INVALID_PARAMETER;
}
