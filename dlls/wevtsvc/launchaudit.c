/*
 * WineExplorer: the Event Log side of the audit of launches into users' sessions (B216 step 2, the review's R4;
 * docs/SESSION0_USER_LAUNCH.md section 7)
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

/* In session 0 only. Session 0's server keeps the outcome of each launch a service of session 0 asked for into a
 * user's session (a ring of numbered records that reading never removes, the review's A2); the service reads them
 * from its own thread (the store has one), keeping its own cursor, and writes them to the System log under our own
 * source, "WineExplorer Session 0": 9100 started, 9101 refused, 9102 when the numbers show records it never saw. Not
 * the caller, nor the session's service manager: neither is the one to write its own audit, and the server cannot
 * write the log. After a restart of the service the cursor starts again at the oldest record the ring keeps, so a
 * record may be written twice then, never lost silently. */

#include <stdarg.h>
#include <stdlib.h>

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windef.h"
#include "winbase.h"
#include "winternl.h"
#include "winnls.h"
#include "winreg.h"
#include "sddl.h"
#include "wine/debug.h"
#include "wine/server.h"

#include "wevtsvc_private.h"

WINE_DEFAULT_DEBUG_CHANNEL(eventlog);

#define LAUNCH_SOURCE L"WineExplorer Session 0"
#define LAUNCH_EVENT_STARTED 9100
#define LAUNCH_EVENT_REFUSED 9101
#define LAUNCH_EVENT_LOST    9102

static unsigned int cursor;  /* the last record's number written */

/* the inserts, NUL-separated, in strings; their count */
static DWORD put_string( WCHAR *strings, DWORD *pos, DWORD max, const WCHAR *s, DWORD len )
{
    DWORD i;

    for (i = 0; i < len && *pos < max - 1; i++)
    {
        WCHAR c = s[i];
        strings[(*pos)++] = (c < 0x20) ? '?' : c;  /* no control characters in a record's text */
    }
    strings[(*pos)++] = 0;
    return 1;
}

static void store_launch( process_id_t caller, unsigned int session, unsigned int status, const BYTE *sid,
                          DWORD sid_len, const WCHAR *image, DWORD image_chars, const WCHAR *cmdline, DWORD cmdline_chars )
{
    struct evt_log *log = store_get_log( L"System", TRUE );
    WCHAR strings[1024], num[32], name[256], domain[256], *sid_str = NULL;
    DWORD pos = 0, count = 0, size, error, name_len = ARRAY_SIZE(name), domain_len = ARRAY_SIZE(domain);
    WORD type = status ? EVENTLOG_WARNING_TYPE : EVENTLOG_INFORMATION_TYPE;
    DWORD id = status ? LAUNCH_EVENT_REFUSED : LAUNCH_EVENT_STARTED;
    const WCHAR *user = L"?";
    SID_NAME_USE use;
    BYTE *rec;

    if (!log) return;
    if (sid_len && IsValidSid( (PSID)sid ))
    {
        if (LookupAccountSidW( NULL, (PSID)sid, name, &name_len, domain, &domain_len, &use ))
        {
            if (*domain && wcslen( domain ) + wcslen( name ) + 2 <= ARRAY_SIZE(domain))
            {
                lstrcatW( domain, L"\\" );
                lstrcatW( domain, name );
                user = domain;
            }
            else user = name;
        }
        else if (ConvertSidToStringSidW( (PSID)sid, &sid_str )) user = sid_str;
    }
    swprintf( num, ARRAY_SIZE(num), L"%04x", caller );
    count += put_string( strings, &pos, ARRAY_SIZE(strings), num, wcslen( num ) );
    swprintf( num, ARRAY_SIZE(num), L"%u", session );
    count += put_string( strings, &pos, ARRAY_SIZE(strings), num, wcslen( num ) );
    count += put_string( strings, &pos, ARRAY_SIZE(strings), user, wcslen( user ) );
    count += put_string( strings, &pos, ARRAY_SIZE(strings), image, image_chars );
    count += put_string( strings, &pos, ARRAY_SIZE(strings), cmdline, cmdline_chars );
    swprintf( num, ARRAY_SIZE(num), L"0x%08x", status );
    count += put_string( strings, &pos, ARRAY_SIZE(strings), num, wcslen( num ) );
    LocalFree( sid_str );

    if (!(rec = evt_build_record( LAUNCH_SOURCE, type, 0, id, sid_len ? sid : NULL, sid_len, strings,
                                  pos * sizeof(WCHAR), count, NULL, 0, &size, &error )))
        return;
    if (!store_append( log, rec, size ))
    {
        notify_log( log );
        journal_record( log->name, LAUNCH_SOURCE, type, id, sid_len ? sid : NULL, sid_len, strings, count,
                        log->next - 1 );
    }
    free( rec );
}

static void store_lost( unsigned int count )
{
    struct evt_log *log = store_get_log( L"System", TRUE );
    WCHAR num[16];
    DWORD size, error;
    BYTE *rec;

    if (!log) return;
    swprintf( num, ARRAY_SIZE(num), L"%u", count );
    if (!(rec = evt_build_record( LAUNCH_SOURCE, EVENTLOG_WARNING_TYPE, 0, LAUNCH_EVENT_LOST, NULL, 0, num,
                                  (wcslen( num ) + 1) * sizeof(WCHAR), 1, NULL, 0, &size, &error )))
        return;
    if (!store_append( log, rec, size ))
    {
        notify_log( log );
        journal_record( log->name, LAUNCH_SOURCE, EVENTLOG_WARNING_TYPE, LAUNCH_EVENT_LOST, NULL, 0, num, 1,
                        log->next - 1 );
    }
    free( rec );
}

/* read what session 0's server kept since the cursor (at most a bounded batch per call, from the service's thread) */
void launch_audit_drain(void)
{
    static BYTE buf[2048];
    unsigned int i;

    for (i = 0; i < 64; i++)
    {
        process_id_t caller = 0;
        unsigned int seq = 0, session = 0, status = 0;
        data_size_t sid_len = 0, image_len = 0, total = 0;
        NTSTATUS ret;

        SERVER_START_REQ( get_session_launch_audit )
        {
            req->after = cursor;
            wine_server_set_reply( req, buf, sizeof(buf) );
            if (!(ret = wine_server_call( req )))
            {
                seq = reply->seq;
                caller = reply->caller_pid;
                session = reply->session;
                status = reply->status;
                sid_len = reply->sid_len;
                image_len = reply->image_len;
                total = wine_server_reply_size( reply );
            }
        }
        SERVER_END_REQ;
        if (ret)
        {
            if (ret != STATUS_NO_MORE_ENTRIES && ret != STATUS_NOT_SUPPORTED)
                WARN( "cannot take the launch audit: %#lx\n", ret );
            return;
        }
        /* a gap after the first record read: the ring dropped records this service never saw */
        if (cursor && seq > cursor + 1) store_lost( seq - cursor - 1 );
        cursor = seq;
        if (sid_len > total || image_len > total - sid_len) continue;
        store_launch( caller, session, status, buf, sid_len, (const WCHAR *)(buf + sid_len), image_len / sizeof(WCHAR),
                      (const WCHAR *)(buf + sid_len + image_len), (total - sid_len - image_len) / sizeof(WCHAR) );
    }
}
