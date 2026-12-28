/*
 * Copyright 2008 Hans Leidekker for CodeWeavers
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
#include "winsock2.h"
#include "ws2ipdef.h"
#include "ws2tcpip.h"
#include "schannel.h"
#include "winhttp.h"
#include "winreg.h"
#include "winternl.h"
#include "iphlpapi.h"
#include "dhcpcsdk.h"
#define COBJMACROS
#include "ole2.h"
#include "dispex.h"
#include "activscp.h"

#include "wine/debug.h"
#include "winhttp_private.h"

WINE_DEFAULT_DEBUG_CHANNEL(winhttp);

#define DEFAULT_RESOLVE_TIMEOUT             0
#define DEFAULT_CONNECT_TIMEOUT             20000
#define DEFAULT_SEND_TIMEOUT                30000
#define DEFAULT_RECEIVE_TIMEOUT             30000
#define DEFAULT_RECEIVE_RESPONSE_TIMEOUT    ~0u

void send_callback( struct object_header *hdr, DWORD status, void *info, DWORD buflen )
{
    if (hdr->callback && (hdr->notify_mask & status))
    {
        TRACE( "%p, %#lx, %p, %lu, %lu\n", hdr, status, info, buflen, hdr->recursion_count );
        InterlockedIncrement( &hdr->recursion_count );
        hdr->callback( hdr->handle, hdr->context, status, info, buflen );
        InterlockedDecrement( &hdr->recursion_count );
        TRACE("returning from %#lx callback\n", status);
    }
}

/***********************************************************************
 *          WinHttpCheckPlatform (winhttp.@)
 */
BOOL WINAPI WinHttpCheckPlatform( void )
{
    TRACE("\n");
    return TRUE;
}

static void session_destroy( struct object_header *hdr )
{
    struct session *session = (struct session *)hdr;

    TRACE("%p\n", session);

    if (session->unload_event) SetEvent( session->unload_event );
    destroy_cookies( session );

    session->cs.DebugInfo->Spare[0] = 0;
    DeleteCriticalSection( &session->cs );
    free( session->agent );
    free( session->proxy_server );
    free( session->proxy_bypass );
    free( session->proxy_username );
    free( session->proxy_password );
    free( session->auto_config_url );
    free( session );
}

static BOOL validate_buffer( void *buffer, DWORD *buflen, DWORD required )
{
    if (!buffer || *buflen < required)
    {
        *buflen = required;
        SetLastError( ERROR_INSUFFICIENT_BUFFER );
        return FALSE;
    }
    return TRUE;
}

static BOOL session_query_option( struct object_header *hdr, DWORD option, void *buffer, DWORD *buflen )
{
    struct session *session = (struct session *)hdr;

    switch (option)
    {
    case WINHTTP_OPTION_REDIRECT_POLICY:
    {
        if (!validate_buffer( buffer, buflen, sizeof(DWORD) )) return FALSE;

        *(DWORD *)buffer = hdr->redirect_policy;
        *buflen = sizeof(DWORD);
        return TRUE;
    }
    case WINHTTP_OPTION_RESOLVE_TIMEOUT:
        if (!validate_buffer( buffer, buflen, sizeof(DWORD) )) return FALSE;

        *(DWORD *)buffer = session->resolve_timeout;
        *buflen = sizeof(DWORD);
        return TRUE;

    case WINHTTP_OPTION_CONNECT_TIMEOUT:
        if (!validate_buffer( buffer, buflen, sizeof(DWORD) )) return FALSE;

        *(DWORD *)buffer = session->connect_timeout;
        *buflen = sizeof(DWORD);
        return TRUE;

    case WINHTTP_OPTION_SEND_TIMEOUT:
        if (!validate_buffer( buffer, buflen, sizeof(DWORD) )) return FALSE;

        *(DWORD *)buffer = session->send_timeout;
        *buflen = sizeof(DWORD);
        return TRUE;

    case WINHTTP_OPTION_RECEIVE_TIMEOUT:
        if (!validate_buffer( buffer, buflen, sizeof(DWORD) )) return FALSE;

        *(DWORD *)buffer = session->receive_timeout;
        *buflen = sizeof(DWORD);
        return TRUE;

    case WINHTTP_OPTION_RECEIVE_RESPONSE_TIMEOUT:
        if (!validate_buffer( buffer, buflen, sizeof(DWORD) )) return FALSE;

        *(DWORD *)buffer = session->receive_response_timeout;
        *buflen = sizeof(DWORD);
        return TRUE;

    case WINHTTP_OPTION_WEB_SOCKET_RECEIVE_BUFFER_SIZE:
        if (!validate_buffer( buffer, buflen, sizeof(DWORD) )) return FALSE;

        *(DWORD *)buffer = session->websocket_receive_buffer_size;
        *buflen = sizeof(DWORD);
        return TRUE;

    case WINHTTP_OPTION_WEB_SOCKET_SEND_BUFFER_SIZE:
        if (!validate_buffer( buffer, buflen, sizeof(DWORD) )) return FALSE;

        *(DWORD *)buffer = session->websocket_send_buffer_size;
        *buflen = sizeof(DWORD);
        return TRUE;

    default:
        FIXME( "unimplemented option %lu\n", option );
        SetLastError( ERROR_INVALID_PARAMETER );
        return FALSE;
    }
}

static BOOL session_set_option( struct object_header *hdr, DWORD option, void *buffer, DWORD buflen )
{
    struct session *session = (struct session *)hdr;

    switch (option)
    {
    case WINHTTP_OPTION_PROXY:
    {
        WINHTTP_PROXY_INFO *pi = buffer;

        FIXME( "dwAccessType %lu lpszProxy %s lpszProxyBypass %s\n", pi->dwAccessType, debugstr_w(pi->lpszProxy),
               debugstr_w(pi->lpszProxyBypass) );
        return TRUE;
    }
    case WINHTTP_OPTION_REDIRECT_POLICY:
    {
        if (buflen != sizeof(hdr->redirect_policy))
        {
            SetLastError( ERROR_INSUFFICIENT_BUFFER );
            return FALSE;
        }
        hdr->redirect_policy = *(DWORD *)buffer;
        TRACE( "redirect_policy %#lx\n", hdr->redirect_policy );
        return TRUE;
    }
    case WINHTTP_OPTION_SECURE_PROTOCOLS:
    {
        if (buflen != sizeof(session->secure_protocols))
        {
            SetLastError( ERROR_INSUFFICIENT_BUFFER );
            return FALSE;
        }
        EnterCriticalSection( &session->cs );
        session->secure_protocols = *(DWORD *)buffer;
        LeaveCriticalSection( &session->cs );
        TRACE( "secure_protocols %#lx\n", session->secure_protocols );
        return TRUE;
    }
    case WINHTTP_OPTION_DISABLE_FEATURE:
        SetLastError( ERROR_WINHTTP_INCORRECT_HANDLE_TYPE );
        return FALSE;

    case WINHTTP_OPTION_RESOLVE_TIMEOUT:
        if (buflen != sizeof(session->resolve_timeout))
        {
            SetLastError( ERROR_INSUFFICIENT_BUFFER );
            return FALSE;
        }
        session->resolve_timeout = *(DWORD *)buffer;
        TRACE( "resolve_timeout %u\n", session->resolve_timeout );
        return TRUE;

    case WINHTTP_OPTION_CONNECT_TIMEOUT:
        if (buflen != sizeof(session->connect_timeout))
        {
            SetLastError( ERROR_INSUFFICIENT_BUFFER );
            return FALSE;
        }
        session->connect_timeout = *(DWORD *)buffer;
        TRACE( "connect_timeout %u\n", session->connect_timeout );
        return TRUE;

    case WINHTTP_OPTION_SEND_TIMEOUT:
        if (buflen != sizeof(session->send_timeout))
        {
            SetLastError( ERROR_INSUFFICIENT_BUFFER );
            return FALSE;
        }
        session->send_timeout = *(DWORD *)buffer;
        TRACE( "send_timeout %u\n", session->send_timeout );
        return TRUE;

    case WINHTTP_OPTION_RECEIVE_TIMEOUT:
        if (buflen != sizeof(session->receive_timeout))
        {
            SetLastError( ERROR_INSUFFICIENT_BUFFER );
            return FALSE;
        }
        session->receive_timeout = *(DWORD *)buffer;
        TRACE( "receive_timeout %u\n", session->receive_timeout );
        return TRUE;

    case WINHTTP_OPTION_RECEIVE_RESPONSE_TIMEOUT:
        if (buflen != sizeof(session->receive_response_timeout))
        {
            SetLastError( ERROR_INSUFFICIENT_BUFFER );
            return FALSE;
        }
        session->receive_response_timeout = *(DWORD *)buffer;
        TRACE( "receive_response_timeout %u\n", session->receive_response_timeout );
        return TRUE;

    case WINHTTP_OPTION_CONFIGURE_PASSPORT_AUTH:
        if (buflen != sizeof(session->passport_flags))
        {
            SetLastError( ERROR_INSUFFICIENT_BUFFER );
            return FALSE;
        }
        session->passport_flags = *(DWORD *)buffer;
        TRACE( "passport_flags %#lx\n", session->passport_flags );
        return TRUE;

    case WINHTTP_OPTION_UNLOAD_NOTIFY_EVENT:
        if (buflen != sizeof(session->unload_event))
        {
            SetLastError( ERROR_INSUFFICIENT_BUFFER );
            return FALSE;
        }
        session->unload_event = *(HANDLE *)buffer;
        TRACE( "unload_event %p\n", session->unload_event );
        return TRUE;

    case WINHTTP_OPTION_MAX_CONNS_PER_SERVER:
        if (buflen != sizeof(DWORD))
        {
            SetLastError( ERROR_INSUFFICIENT_BUFFER );
            return FALSE;
        }
        FIXME( "WINHTTP_OPTION_MAX_CONNS_PER_SERVER: %lu\n", *(DWORD *)buffer );
        return TRUE;

    case WINHTTP_OPTION_MAX_CONNS_PER_1_0_SERVER:
        if (buflen != sizeof(DWORD))
        {
            SetLastError( ERROR_INSUFFICIENT_BUFFER );
            return FALSE;
        }
        FIXME( "WINHTTP_OPTION_MAX_CONNS_PER_1_0_SERVER: %lu\n", *(DWORD *)buffer );
        return TRUE;

    case WINHTTP_OPTION_WEB_SOCKET_RECEIVE_BUFFER_SIZE:
    {
        if (buflen != sizeof(session->websocket_receive_buffer_size))
        {
            SetLastError( ERROR_INSUFFICIENT_BUFFER );
            return FALSE;
        }
        session->websocket_receive_buffer_size = *(DWORD *)buffer;
        TRACE( "websocket_receive_buffer_size %u\n", session->websocket_receive_buffer_size );
        return TRUE;
    }
    case WINHTTP_OPTION_WEB_SOCKET_SEND_BUFFER_SIZE:
    {
        if (buflen != sizeof(session->websocket_send_buffer_size))
        {
            SetLastError( ERROR_INSUFFICIENT_BUFFER );
            return FALSE;
        }
        session->websocket_send_buffer_size = *(DWORD *)buffer;
        TRACE( "websocket_send_buffer_size %#x\n", session->websocket_send_buffer_size );
        return TRUE;
    }
    case WINHTTP_OPTION_DECOMPRESSION:
    {
        DWORD decompression;

        if (buflen != sizeof(decompression))
        {
            SetLastError( ERROR_INSUFFICIENT_BUFFER );
            return FALSE;
        }
        decompression = *(DWORD *)buffer;
        if (decompression & ~WINHTTP_DECOMPRESSION_FLAG_ALL)
        {
            FIXME( "unknown compression types %lx\n", decompression );
            return FALSE;
        }
        TRACE( "decompression %#lx\n", decompression );
        session->hdr.decompression = decompression;
        return TRUE;
    }
    case WINHTTP_OPTION_ENABLE_HTTP_PROTOCOL:
        if (buflen != sizeof(DWORD))
        {
            SetLastError( ERROR_INSUFFICIENT_BUFFER );
            return FALSE;
        }
        FIXME( "WINHTTP_OPTION_ENABLE_HTTP_PROTOCOL: %lx\n", *(DWORD *)buffer );
        return TRUE;

    case WINHTTP_OPTION_IPV6_FAST_FALLBACK:
        if (buflen != sizeof(BOOL))
        {
            SetLastError( ERROR_INSUFFICIENT_BUFFER );
            return FALSE;
        }
        FIXME( "WINHTTP_OPTION_IPV6_FAST_FALLBACK: %d\n", *(BOOL *)buffer );
        return TRUE;

    case WINHTTP_OPTION_ASSURED_NON_BLOCKING_CALLBACKS:
        if (buflen != sizeof(BOOL))
        {
            SetLastError( ERROR_INSUFFICIENT_BUFFER );
            return FALSE;
        }
        FIXME( "WINHTTP_OPTION_ASSURED_NON_BLOCKING_CALLBACKS: %d\n", *(BOOL *)buffer );
        return TRUE;

    case WINHTTP_OPTION_ENABLE_HTTP2_PLUS_CLIENT_CERT:
    {
        FIXME( "WINHTTP_OPTION_ENABLE_HTTP2_PLUS_CLIENT_CERT: %d\n", *(BOOL *)buffer );
        return TRUE;
    }

    default:
        FIXME( "unimplemented option %lu\n", option );
        SetLastError( ERROR_WINHTTP_INVALID_OPTION );
        return FALSE;
    }
}

static const struct object_vtbl session_vtbl =
{
    NULL,
    session_destroy,
    session_query_option,
    session_set_option
};

static BOOL get_ie_proxy_config( WINHTTP_CURRENT_USER_IE_PROXY_CONFIG *config, BOOL *has_stored_settings );

/***********************************************************************
 *          WinHttpOpen (winhttp.@)
 */
HINTERNET WINAPI WinHttpOpen( LPCWSTR agent, DWORD access, LPCWSTR proxy, LPCWSTR bypass, DWORD flags )
{
    static LONG last_id;
    struct session *session;
    HINTERNET handle = NULL;

    TRACE( "%s, %lu, %s, %s, %#lx\n", debugstr_w(agent), access, debugstr_w(proxy), debugstr_w(bypass), flags );
    if (flags & ~WINHTTP_FLAG_ASYNC) FIXME( "flags %#lx not supported\n", flags );

    if (!(session = calloc( 1, sizeof(*session) ))) return NULL;

    session->hdr.type = WINHTTP_HANDLE_TYPE_SESSION;
    session->hdr.vtbl = &session_vtbl;
    session->hdr.flags = flags;
    session->hdr.refs = 1;
    session->hdr.redirect_policy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    session->id = InterlockedIncrement( &last_id );
    session->resolve_timeout = DEFAULT_RESOLVE_TIMEOUT;
    session->connect_timeout = DEFAULT_CONNECT_TIMEOUT;
    session->send_timeout = DEFAULT_SEND_TIMEOUT;
    session->receive_timeout = DEFAULT_RECEIVE_TIMEOUT;
    session->receive_response_timeout = DEFAULT_RECEIVE_RESPONSE_TIMEOUT;
    session->websocket_receive_buffer_size = 32768;
    session->websocket_send_buffer_size = 32768;
    list_init( &session->cookie_cache );
    InitializeCriticalSectionEx( &session->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    session->cs.DebugInfo->Spare[0] = (DWORD_PTR)(__FILE__ ": session.cs");

    if (agent && !(session->agent = wcsdup( agent ))) goto end;
    if (access == WINHTTP_ACCESS_TYPE_DEFAULT_PROXY)
    {
        WINHTTP_PROXY_INFO info;
        BOOL ok;

        memset( &info, 0, sizeof(info) );
        WinHttpGetDefaultProxyConfiguration( &info );
        session->access = info.dwAccessType;
        ok = (!info.lpszProxy || (session->proxy_server = wcsdup( info.lpszProxy ))) &&
             (!info.lpszProxyBypass || (session->proxy_bypass = wcsdup( info.lpszProxyBypass )));
        GlobalFree( info.lpszProxy );
        GlobalFree( info.lpszProxyBypass );
        if (!ok) goto end;
    }
    else if (access == WINHTTP_ACCESS_TYPE_NAMED_PROXY)
    {
        session->access = access;
        if (proxy && !(session->proxy_server = wcsdup( proxy ))) goto end;
        if (bypass && !(session->proxy_bypass = wcsdup( bypass ))) goto end;
    }
    else if (access == WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY)
    {
        WINHTTP_CURRENT_USER_IE_PROXY_CONFIG config;
        BOOL has_stored = FALSE, ok = TRUE;

        session->access = access;
        if (get_ie_proxy_config( &config, &has_stored ))
        {
            if (config.lpszProxy && config.lpszProxy[0])
                ok = !!(session->proxy_server = wcsdup( config.lpszProxy ));
            if (ok && config.lpszProxyBypass && config.lpszProxyBypass[0])
                ok = !!(session->proxy_bypass = wcsdup( config.lpszProxyBypass ));
            if (ok && config.lpszAutoConfigUrl && config.lpszAutoConfigUrl[0])
                ok = !!(session->auto_config_url = wcsdup( config.lpszAutoConfigUrl ));
            /* Only enable WPAD when the user actually stored DefaultConnectionSettings
             * with PROXY_AUTODETECT_SETTINGS set; avoid paying DNS/DHCP timeouts on
             * ordinary machines with no stored IE proxy configuration. */
            session->auto_detect = has_stored && config.fAutoDetect;
            GlobalFree( config.lpszAutoConfigUrl );
            GlobalFree( config.lpszProxy );
            GlobalFree( config.lpszProxyBypass );
            if (!ok) goto end;
        }
        if (!session->proxy_server && !session->auto_config_url && !session->auto_detect)
        {
            WINHTTP_PROXY_INFO info;

            memset( &info, 0, sizeof(info) );
            WinHttpGetDefaultProxyConfiguration( &info );
            ok = (!info.lpszProxy || (session->proxy_server = wcsdup( info.lpszProxy ))) &&
                 (!info.lpszProxyBypass || (session->proxy_bypass = wcsdup( info.lpszProxyBypass )));
            GlobalFree( info.lpszProxy );
            GlobalFree( info.lpszProxyBypass );
            if (!ok) goto end;
        }
    }

    handle = alloc_handle( &session->hdr );

end:
    release_object( &session->hdr );
    TRACE("returning %p\n", handle);
    if (handle) SetLastError( ERROR_SUCCESS );
    return handle;
}

static void connect_destroy( struct object_header *hdr )
{
    struct connect *connect = (struct connect *)hdr;

    TRACE("%p\n", connect);

    release_object( &connect->session->hdr );
    if (connect->parent) release_object( &connect->parent->hdr );

    free( connect->hostname );
    free( connect->servername );
    free( connect );
}

static BOOL connect_query_option( struct object_header *hdr, DWORD option, void *buffer, DWORD *buflen )
{
    struct connect *connect = (struct connect *)hdr;

    switch (option)
    {
    case WINHTTP_OPTION_PARENT_HANDLE:
    {
        if (!validate_buffer( buffer, buflen, sizeof(HINTERNET) )) return FALSE;

        *(HINTERNET *)buffer = connect->session->hdr.handle;
        *buflen = sizeof(HINTERNET);
        return TRUE;
    }
    case WINHTTP_OPTION_RESOLVE_TIMEOUT:
        if (!validate_buffer( buffer, buflen, sizeof(DWORD) )) return FALSE;

        *(DWORD *)buffer = connect->session->resolve_timeout;
        *buflen = sizeof(DWORD);
        return TRUE;

    case WINHTTP_OPTION_CONNECT_TIMEOUT:
        if (!validate_buffer( buffer, buflen, sizeof(DWORD) )) return FALSE;

        *(DWORD *)buffer = connect->session->connect_timeout;
        *buflen = sizeof(DWORD);
        return TRUE;

    case WINHTTP_OPTION_SEND_TIMEOUT:
        if (!validate_buffer( buffer, buflen, sizeof(DWORD) )) return FALSE;

        *(DWORD *)buffer = connect->session->send_timeout;
        *buflen = sizeof(DWORD);
        return TRUE;

    case WINHTTP_OPTION_RECEIVE_TIMEOUT:
        if (!validate_buffer( buffer, buflen, sizeof(DWORD) )) return FALSE;

        *(DWORD *)buffer = connect->session->receive_timeout;
        *buflen = sizeof(DWORD);
        return TRUE;

    case WINHTTP_OPTION_RECEIVE_RESPONSE_TIMEOUT:
        if (!validate_buffer( buffer, buflen, sizeof(DWORD) )) return FALSE;

        *(DWORD *)buffer = connect->session->receive_response_timeout;
        *buflen = sizeof(DWORD);
        return TRUE;

    default:
        FIXME( "unimplemented option %lu\n", option );
        SetLastError( ERROR_INVALID_PARAMETER );
        return FALSE;
    }
}

static const struct object_vtbl connect_vtbl =
{
    NULL,
    connect_destroy,
    connect_query_option,
    NULL
};

static BOOL wildcard_match( const WCHAR *str, const WCHAR *pat )
{
    const WCHAR *star = NULL, *ss = NULL;

    while (*str)
    {
        if (*pat == '*')
        {
            star = pat++;
            ss = str;
        }
        else if (!wcsnicmp( pat, str, 1 ))
        {
            pat++;
            str++;
        }
        else if (star)
        {
            pat = star + 1;
            str = ++ss;
        }
        else
            return FALSE;
    }
    while (*pat == '*') pat++;
    return !*pat;
}

static BOOL domain_matches( const WCHAR *server, const WCHAR *domain )
{
    if (!wcsicmp( domain, L"<local>" ))
        return !wcschr( server, '.' );
    if (domain[0] == '*' && domain[1] == '\0')
        return TRUE;
    if (domain[0] == '*' && domain[1] == '.' && !wcschr( domain + 2, '*' ))
    {
        LPCWSTR dot;

        /* For a hostname to match a wildcard like *.a.b, the last domain must
         * match exactly on a dot boundary (so www.foo.a.b matches, but a.b and
         * www.ab.c for *.b.c do not).
         */
        dot = wcschr( server, '.' );
        if (dot)
        {
            int len = lstrlenW( dot + 1 );
            int wlen = lstrlenW( domain + 2 );

            if (len > wlen)
            {
                LPCWSTR ptr = dot + len + 1 - wlen;
                return !wcsicmp( ptr, domain + 2 ) && *(ptr - 1) == '.';
            }
            return !wcsicmp( dot + 1, domain + 2 );
        }
        return FALSE;
    }
    if (wcschr( domain, '*' ))
        return wildcard_match( server, domain );
    return !wcsicmp( server, domain );
}

/* Matches INTERNET_MAX_HOST_NAME_LENGTH in wininet.h, also RFC 1035 */
#define MAX_HOST_NAME_LENGTH 256

static BOOL parse_bypass_entry( const WCHAR *entry, WCHAR *host, size_t host_cap, INTERNET_PORT *out_port )
{
    const WCHAR *colon, *close, *end;
    size_t len;

    *out_port = 0;
    while (*entry == ' ' || *entry == '\t') entry++;
    end = entry + lstrlenW( entry );
    while (end > entry && (end[-1] == ' ' || end[-1] == '\t')) end--;
    if (end == entry) return FALSE;

    if (entry[0] == '[')
    {
        close = wcschr( entry, ']' );
        if (!close || close >= end) return FALSE;
        len = close - (entry + 1);
        if (!len || len >= host_cap) return FALSE;
        memcpy( host, entry + 1, len * sizeof(WCHAR) );
        host[len] = 0;
        if (close + 1 < end && close[1] == ':')
        {
            WCHAR *num_end;
            long p = wcstol( close + 2, &num_end, 10 );
            if (num_end != end || p <= 0 || p > 65535) return FALSE;
            *out_port = (INTERNET_PORT)p;
        }
        else if (close + 1 != end)
            return FALSE;
        return TRUE;
    }

    colon = wcschr( entry, ':' );
    if (colon && colon < end && colon == wcsrchr( entry, ':' ))
    {
        WCHAR *num_end;
        long p = wcstol( colon + 1, &num_end, 10 );
        if (num_end != end || p <= 0 || p > 65535) return FALSE;
        *out_port = (INTERNET_PORT)p;
        end = colon;
    }
    len = end - entry;
    if (!len || len >= host_cap) return FALSE;
    memcpy( host, entry, len * sizeof(WCHAR) );
    host[len] = 0;
    return TRUE;
}

static BOOL is_loopback_host( const WCHAR *server )
{
    struct in_addr in4;
    struct in6_addr in6;

    if (!server || !*server) return FALSE;
    if (!wcsicmp( server, L"localhost" )) return TRUE;
    if (InetPtonW( AF_INET, server, &in4 ) == 1)
        return ((const BYTE *)&in4.s_addr)[0] == 127;
    if (server[0] == '[')
    {
        WCHAR buf[INET6_ADDRSTRLEN];
        size_t len = wcslen( server );
        if (len >= 3 && server[len - 1] == ']' && len - 2 < ARRAY_SIZE(buf))
        {
            memcpy( buf, server + 1, (len - 2) * sizeof(WCHAR) );
            buf[len - 2] = 0;
            if (InetPtonW( AF_INET6, buf, &in6 ) == 1)
                return IN6_IS_ADDR_LOOPBACK( &in6 );
        }
        return FALSE;
    }
    if (InetPtonW( AF_INET6, server, &in6 ) == 1)
        return IN6_IS_ADDR_LOOPBACK( &in6 );
    return FALSE;
}

static BOOL should_bypass_proxy( const WCHAR *bypass, const WCHAR *server, INTERNET_PORT port )
{
    const WCHAR *ptr;
    BOOL ret = FALSE;

    if (!server) return FALSE;
    /* Measured on Windows 11 (26300): loopback hosts always bypass a named proxy
     * in WinHTTP, even when "<-loopback>" (WinINet) is present in the bypass list. */
    if (is_loopback_host( server ))
        return TRUE;
    if (!bypass) return FALSE;
    ptr = bypass;
    while (*ptr && !ret)
    {
        const WCHAR *start, *end;
        WCHAR entry[MAX_HOST_NAME_LENGTH], host[MAX_HOST_NAME_LENGTH];
        INTERNET_PORT entry_port;

        while (*ptr == ';' || *ptr == ' ' || *ptr == '\t') ptr++;
        if (!*ptr) break;
        start = ptr;
        end = start;
        while (*end && *end != ';' && *end != ' ' && *end != '\t') end++;
        if (end - start < MAX_HOST_NAME_LENGTH)
        {
            memcpy( entry, start, (end - start) * sizeof(WCHAR) );
            entry[end - start] = 0;
            if (parse_bypass_entry( entry, host, ARRAY_SIZE(host), &entry_port ) &&
                (!entry_port || entry_port == port))
                ret = domain_matches( server, host );
        }
        ptr = end;
    }
    return ret;
}

static BOOL parse_proxy_address( const WCHAR *entry, size_t len, WCHAR **out_host, INTERNET_PORT *out_port )
{
    INTERNET_PORT default_port = INTERNET_DEFAULT_HTTP_PORT;
    const WCHAR *p = entry, *end = entry + len;
    const WCHAR *slash, *scheme_end, *colon, *close;
    size_t host_len;
    WCHAR *host;

    while (p < end && (*p == ' ' || *p == '\t')) p++;
    while (end > p && (end[-1] == ' ' || end[-1] == '\t')) end--;
    if (p >= end) return FALSE;

    scheme_end = NULL;
    for (slash = p; slash + 2 < end; slash++)
    {
        if (slash[0] == ':' && slash[1] == '/' && slash[2] == '/')
        {
            scheme_end = slash;
            break;
        }
    }
    if (scheme_end)
    {
        size_t slen = scheme_end - p;
        if (slen == 4 && !wcsnicmp( p, L"http", 4 ))
            default_port = INTERNET_DEFAULT_HTTP_PORT;
        else if (slen == 5 && !wcsnicmp( p, L"https", 5 ))
            default_port = INTERNET_DEFAULT_HTTPS_PORT;
        else
            return FALSE; /* unsupported scheme (e.g. socks://) */
        p = scheme_end + 3;
    }

    for (slash = p; slash < end; slash++)
    {
        if (*slash == '/')
        {
            end = slash;
            break;
        }
    }
    if (p >= end) return FALSE;

    if (*p == '[')
    {
        close = p + 1;
        while (close < end && *close != ']') close++;
        if (close >= end || close == p + 1) return FALSE;
        host_len = close - (p + 1);
        *out_port = default_port;
        if (close + 1 < end)
        {
            WCHAR portbuf[16];
            WCHAR *num_end;
            size_t plen;
            long port_val;

            if (close[1] != ':') return FALSE;
            plen = end - (close + 2);
            if (plen)
            {
                if (plen >= ARRAY_SIZE(portbuf)) return FALSE;
                memcpy( portbuf, close + 2, plen * sizeof(WCHAR) );
                portbuf[plen] = 0;
                port_val = wcstol( portbuf, &num_end, 10 );
                if (num_end != portbuf + plen || port_val <= 0 || port_val > 65535) return FALSE;
                *out_port = (INTERNET_PORT)port_val;
            }
        }
        p++;
    }
    else
    {
        colon = NULL;
        for (slash = p; slash < end; slash++)
            if (*slash == ':') colon = slash;
        if (colon)
        {
            WCHAR portbuf[16];
            WCHAR *num_end;
            size_t plen = end - (colon + 1);

            host_len = colon - p;
            *out_port = default_port;
            if (plen)
            {
                long port_val;
                if (plen >= ARRAY_SIZE(portbuf)) return FALSE;
                memcpy( portbuf, colon + 1, plen * sizeof(WCHAR) );
                portbuf[plen] = 0;
                port_val = wcstol( portbuf, &num_end, 10 );
                if (num_end != portbuf + plen || port_val <= 0 || port_val > 65535) return FALSE;
                *out_port = (INTERNET_PORT)port_val;
            }
        }
        else
        {
            host_len = end - p;
            *out_port = default_port;
        }
    }

    if (!host_len) return FALSE;
    if (!(host = malloc( (host_len + 1) * sizeof(WCHAR) )))
    {
        SetLastError( ERROR_OUTOFMEMORY );
        return FALSE;
    }
    memcpy( host, p, host_len * sizeof(WCHAR) );
    host[host_len] = 0;
    *out_host = host;
    return TRUE;
}

static BOOL select_proxy_for_protocol( const WCHAR *proxy_list, BOOL is_secure,
                                       WCHAR **out_host, INTERNET_PORT *out_port )
{
    const WCHAR *target = is_secure ? L"https" : L"http";
    size_t target_len = is_secure ? 5 : 4;
    const WCHAR *p, *plain = NULL;
    size_t plain_len = 0;

    *out_host = NULL;
    *out_port = 0;
    if (!proxy_list || !*proxy_list) return FALSE;

    p = proxy_list;
    while (*p)
    {
        const WCHAR *start, *end, *eq = NULL, *q;

        while (*p == ';' || *p == ' ' || *p == '\t') p++;
        if (!*p) break;
        start = p;
        end = start;
        while (*end && *end != ';' && *end != ' ' && *end != '\t')
        {
            if (*end == '=' && !eq) eq = end;
            end++;
        }
        if (eq)
        {
            if ((size_t)(eq - start) == target_len && !wcsnicmp( start, target, target_len ))
            {
                SetLastError( ERROR_SUCCESS );
                return parse_proxy_address( eq + 1, end - (eq + 1), out_host, out_port );
            }
        }
        else if (!plain)
        {
            q = start;
            while (q < end && (*q == ' ' || *q == '\t')) q++;
            if (q < end)
            {
                plain = q;
                plain_len = end - q;
            }
        }
        p = end;
    }

    if (plain)
    {
        SetLastError( ERROR_SUCCESS );
        return parse_proxy_address( plain, plain_len, out_host, out_port );
    }
    return FALSE;
}

/* For a request that goes to another server than the one its program connected to. The others of the program must not follow. */
struct connect *create_private_connect( struct connect *parent )
{
    struct connect *connect;

    if (!(connect = calloc( 1, sizeof(*connect) ))) return NULL;
    connect->hdr = parent->hdr; /* a program that asks for the parent of its request gets the handle it knows */
    connect->hdr.refs = 1;
    connect->hdr.callback = NULL;
    addref_object( &parent->session->hdr );
    connect->session = parent->session;
    addref_object( &parent->hdr );
    connect->parent = parent;
    return connect;
}

BOOL set_server_for_hostname( struct connect *connect, const WCHAR *server, INTERNET_PORT port )
{
    if (!server) return TRUE;
    free( connect->servername );
    connect->resolved = FALSE;
    if (!(connect->servername = wcsdup( server ))) return FALSE;
    connect->serverport = port;
    return TRUE;
}

#define AUTO_PROXY_CACHE_MS     60000
#define AUTO_PROXY_TIMEOUT_MS   5000
#define DEAD_PROXY_TTL_MS       (5 * 60 * 1000)
#define MAX_PAC_CACHE_ENTRIES   64
#define MAX_PAC_FAILED_ENTRIES  16
#define MAX_DEAD_PROXIES        32
#define MAX_PAC_SCRIPT_SIZE     (1024 * 1024)
#define PAC_DOWNLOAD_DEADLINE_MS 10000

struct pac_cache_entry
{
    struct list entry;
    WCHAR *config_url;
    BOOL auto_detect;
    WCHAR *origin;
    WCHAR *raw;
    ULONGLONG time;
};

struct pac_failed_entry
{
    struct list entry;
    WCHAR *config_url;
    BOOL auto_detect;
    WCHAR *origin; /* NULL for detection/download failure, set for per-origin script error (S8) */
    ULONGLONG failed_until;
};

struct dead_proxy_entry
{
    struct list entry;
    WCHAR *host;
    INTERNET_PORT port;
    ULONGLONG dead_until;
};

/* Process-wide PAC result cache, failed-config cache, and dead-proxy list (S2).
 * Never held during network access or script execution. */
static SRWLOCK auto_proxy_lock = SRWLOCK_INIT;
static struct list pac_result_cache = LIST_INIT( pac_result_cache );
static unsigned int pac_result_count;
static struct list pac_failed_cache = LIST_INIT( pac_failed_cache );
static unsigned int pac_failed_count;
static struct list global_dead_proxies = LIST_INIT( global_dead_proxies );
static unsigned int global_dead_count;

static BOOL wcs_opt_eq( const WCHAR *a, const WCHAR *b )
{
    if (!a && !b) return TRUE;
    if (!a || !b) return FALSE;
    return !wcscmp( a, b );
}

static BOOL wcs_opt_ieq( const WCHAR *a, const WCHAR *b )
{
    if (!a && !b) return TRUE;
    if (!a || !b) return FALSE;
    return !wcsicmp( a, b );
}

static BOOL is_proxy_dead_locked( const WCHAR *host, INTERNET_PORT port, ULONGLONG now )
{
    struct dead_proxy_entry *dp, *next;

    LIST_FOR_EACH_ENTRY_SAFE( dp, next, &global_dead_proxies, struct dead_proxy_entry, entry )
    {
        if (now >= dp->dead_until)
        {
            list_remove( &dp->entry );
            global_dead_count--;
            free( dp->host );
            free( dp );
            continue;
        }
        if (dp->port == port && !wcsicmp( dp->host, host ))
            return TRUE;
    }
    return FALSE;
}

void mark_proxy_dead( const WCHAR *host, INTERNET_PORT port )
{
    struct dead_proxy_entry *dp, *next;
    ULONGLONG now = GetTickCount64();

    if (!host || !*host) return;
    AcquireSRWLockExclusive( &auto_proxy_lock );
    LIST_FOR_EACH_ENTRY_SAFE( dp, next, &global_dead_proxies, struct dead_proxy_entry, entry )
    {
        if (now >= dp->dead_until)
        {
            list_remove( &dp->entry );
            global_dead_count--;
            free( dp->host );
            free( dp );
            continue;
        }
        if (dp->port == port && !wcsicmp( dp->host, host ))
        {
            dp->dead_until = now + DEAD_PROXY_TTL_MS;
            list_remove( &dp->entry );
            list_add_tail( &global_dead_proxies, &dp->entry );
            ReleaseSRWLockExclusive( &auto_proxy_lock );
            return;
        }
    }
    while (global_dead_count >= MAX_DEAD_PROXIES && !list_empty( &global_dead_proxies ))
    {
        dp = LIST_ENTRY( list_head( &global_dead_proxies ), struct dead_proxy_entry, entry );
        list_remove( &dp->entry );
        global_dead_count--;
        free( dp->host );
        free( dp );
    }
    if ((dp = calloc( 1, sizeof(*dp) )))
    {
        if ((dp->host = wcsdup( host )))
        {
            dp->port = port;
            dp->dead_until = now + DEAD_PROXY_TTL_MS;
            list_add_tail( &global_dead_proxies, &dp->entry );
            global_dead_count++;
        }
        else free( dp );
    }
    ReleaseSRWLockExclusive( &auto_proxy_lock );
}

static BOOL lookup_pac_cache( const WCHAR *config_url, BOOL auto_detect, const WCHAR *origin,
                              BOOL *failed, BOOL *hit, WCHAR **out_raw, BOOL *oom )
{
    struct pac_failed_entry *fe, *fnext;
    struct pac_cache_entry *ce, *cnext;
    ULONGLONG now = GetTickCount64();

    *failed = FALSE;
    *hit = FALSE;
    *out_raw = NULL;
    *oom = FALSE;

    AcquireSRWLockExclusive( &auto_proxy_lock );
    LIST_FOR_EACH_ENTRY_SAFE( fe, fnext, &pac_failed_cache, struct pac_failed_entry, entry )
    {
        if (now >= fe->failed_until)
        {
            list_remove( &fe->entry );
            pac_failed_count--;
            free( fe->config_url );
            free( fe->origin );
            free( fe );
            continue;
        }
        if (fe->auto_detect == auto_detect && wcs_opt_eq( fe->config_url, config_url ) &&
            (!fe->origin || !wcsicmp( fe->origin, origin )))
        {
            *failed = TRUE;
            ReleaseSRWLockExclusive( &auto_proxy_lock );
            return TRUE;
        }
    }
    LIST_FOR_EACH_ENTRY_SAFE( ce, cnext, &pac_result_cache, struct pac_cache_entry, entry )
    {
        if (now - ce->time >= AUTO_PROXY_CACHE_MS)
        {
            list_remove( &ce->entry );
            pac_result_count--;
            free( ce->config_url );
            free( ce->origin );
            free( ce->raw );
            free( ce );
            continue;
        }
        if (ce->auto_detect == auto_detect && wcs_opt_eq( ce->config_url, config_url ) &&
            !wcsicmp( ce->origin, origin ))
        {
            if (ce->raw && !(*out_raw = wcsdup( ce->raw )))
                *oom = TRUE;
            else
                *hit = TRUE;
            ReleaseSRWLockExclusive( &auto_proxy_lock );
            return TRUE;
        }
    }
    ReleaseSRWLockExclusive( &auto_proxy_lock );
    return FALSE;
}

static void store_pac_result( const WCHAR *config_url, BOOL auto_detect, const WCHAR *origin, const WCHAR *raw )
{
    struct pac_cache_entry *ce, *cnext;
    ULONGLONG now = GetTickCount64();
    WCHAR *new_cfg = NULL, *new_origin, *new_raw = NULL;

    if (config_url && !(new_cfg = wcsdup( config_url ))) return;
    if (!(new_origin = wcsdup( origin ))) { free( new_cfg ); return; }
    if (raw && !(new_raw = wcsdup( raw ))) { free( new_cfg ); free( new_origin ); return; }

    AcquireSRWLockExclusive( &auto_proxy_lock );
    LIST_FOR_EACH_ENTRY_SAFE( ce, cnext, &pac_result_cache, struct pac_cache_entry, entry )
    {
        if (now - ce->time >= AUTO_PROXY_CACHE_MS ||
            (ce->auto_detect == auto_detect && wcs_opt_eq( ce->config_url, config_url ) &&
             !wcsicmp( ce->origin, origin )))
        {
            list_remove( &ce->entry );
            pac_result_count--;
            free( ce->config_url );
            free( ce->origin );
            free( ce->raw );
            free( ce );
        }
    }
    while (pac_result_count >= MAX_PAC_CACHE_ENTRIES && !list_empty( &pac_result_cache ))
    {
        ce = LIST_ENTRY( list_head( &pac_result_cache ), struct pac_cache_entry, entry );
        list_remove( &ce->entry );
        pac_result_count--;
        free( ce->config_url );
        free( ce->origin );
        free( ce->raw );
        free( ce );
    }
    if ((ce = calloc( 1, sizeof(*ce) )))
    {
        ce->config_url = new_cfg;
        ce->auto_detect = auto_detect;
        ce->origin = new_origin;
        ce->raw = new_raw;
        ce->time = now;
        list_add_tail( &pac_result_cache, &ce->entry );
        pac_result_count++;
        new_cfg = new_origin = new_raw = NULL;
    }
    ReleaseSRWLockExclusive( &auto_proxy_lock );
    free( new_cfg );
    free( new_origin );
    free( new_raw );
}

static void store_pac_failure( const WCHAR *config_url, BOOL auto_detect, const WCHAR *origin )
{
    struct pac_failed_entry *fe, *fnext;
    ULONGLONG now = GetTickCount64();
    WCHAR *new_cfg = NULL, *new_origin = NULL;

    if (config_url && !(new_cfg = wcsdup( config_url ))) return;
    if (origin && !(new_origin = wcsdup( origin ))) { free( new_cfg ); return; }

    AcquireSRWLockExclusive( &auto_proxy_lock );
    LIST_FOR_EACH_ENTRY_SAFE( fe, fnext, &pac_failed_cache, struct pac_failed_entry, entry )
    {
        if (now >= fe->failed_until ||
            (fe->auto_detect == auto_detect && wcs_opt_eq( fe->config_url, config_url ) &&
             wcs_opt_ieq( fe->origin, origin )))
        {
            list_remove( &fe->entry );
            pac_failed_count--;
            free( fe->config_url );
            free( fe->origin );
            free( fe );
        }
    }
    while (pac_failed_count >= MAX_PAC_FAILED_ENTRIES && !list_empty( &pac_failed_cache ))
    {
        fe = LIST_ENTRY( list_head( &pac_failed_cache ), struct pac_failed_entry, entry );
        list_remove( &fe->entry );
        pac_failed_count--;
        free( fe->config_url );
        free( fe->origin );
        free( fe );
    }
    if ((fe = calloc( 1, sizeof(*fe) )))
    {
        fe->config_url = new_cfg;
        fe->auto_detect = auto_detect;
        fe->origin = new_origin;
        fe->failed_until = now + AUTO_PROXY_CACHE_MS; /* S3: expires after 1 minute */
        list_add_tail( &pac_failed_cache, &fe->entry );
        pac_failed_count++;
        new_cfg = new_origin = NULL;
    }
    ReleaseSRWLockExclusive( &auto_proxy_lock );
    free( new_cfg );
    free( new_origin );
}

void free_proxy_candidates( struct proxy_candidate *cands, unsigned int count )
{
    unsigned int i;
    if (!cands) return;
    for (i = 0; i < count; i++) free( cands[i].host );
    free( cands );
}

static BOOL append_candidate( struct proxy_candidate **cands, unsigned int *count,
                              WCHAR *host, INTERNET_PORT port )
{
    struct proxy_candidate *tmp;

    if (!(tmp = realloc( *cands, (*count + 1) * sizeof(**cands) )))
    {
        free( host );
        return FALSE;
    }
    *cands = tmp;
    (*cands)[*count].host = host;
    (*cands)[*count].port = port;
    (*count)++;
    return TRUE;
}

/* Parse a PAC return string such as "PROXY a:80; SOCKS c:1080; PROXY b:81; DIRECT"
 * into ordered candidates. SOCKS and unknown directives are skipped; DIRECT is
 * added only when the script explicitly names it (or when the result is empty).
 * Dead proxies are filtered out; if every proxy was dead, retry them all (S4). */
static BOOL parse_pac_candidates_pass( const WCHAR *raw, BOOL ignore_dead,
                                       struct proxy_candidate **out_cands, unsigned int *out_count,
                                       BOOL *saw_dead )
{
    struct proxy_candidate *cands = NULL;
    unsigned int count = 0;
    const WCHAR *p = raw;
    ULONGLONG now = GetTickCount64();

    *out_cands = NULL;
    *out_count = 0;
    *saw_dead = FALSE;
    if (!raw || !*raw) return TRUE;

    while (*p)
    {
        const WCHAR *start, *end;
        size_t len;

        while (*p == ';' || *p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (!*p) break;
        start = p;
        end = start;
        while (*end && *end != ';') end++;
        p = end;
        while (end > start && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r' || end[-1] == '\n')) end--;
        len = end - start;
        if (!len) continue;

        if (len == 6 && !wcsnicmp( start, L"DIRECT", 6 ))
        {
            if (!append_candidate( &cands, &count, NULL, 0 ))
            {
                free_proxy_candidates( cands, count );
                return FALSE;
            }
        }
        else if (len > 5 && !wcsnicmp( start, L"PROXY", 5 ) && (start[5] == ' ' || start[5] == '\t'))
        {
            WCHAR *host = NULL;
            INTERNET_PORT port = 0;
            BOOL dead = FALSE;

            SetLastError( ERROR_SUCCESS );
            if (parse_proxy_address( start + 5, end - (start + 5), &host, &port ))
            {
                if (!ignore_dead)
                {
                    AcquireSRWLockExclusive( &auto_proxy_lock );
                    dead = is_proxy_dead_locked( host, port, now );
                    ReleaseSRWLockExclusive( &auto_proxy_lock );
                }
                if (dead)
                {
                    TRACE( "skipping dead PAC proxy %s:%u\n", debugstr_w(host), port );
                    *saw_dead = TRUE;
                    free( host );
                }
                else if (!append_candidate( &cands, &count, host, port ))
                {
                    free_proxy_candidates( cands, count );
                    return FALSE;
                }
            }
            else if (GetLastError() == ERROR_OUTOFMEMORY)
            {
                free_proxy_candidates( cands, count );
                return FALSE;
            }
        }
        else
        {
            /* Skip SOCKS/SOCKS4/SOCKS5 and any other unrecognized directives. */
            TRACE( "skipping PAC entry %s\n", debugstr_wn(start, len) );
        }
    }

    *out_cands = cands;
    *out_count = count;
    return TRUE;
}

static BOOL parse_pac_candidates( const WCHAR *raw, struct proxy_candidate **out_cands, unsigned int *out_count )
{
    BOOL saw_dead = FALSE, has_non_ws = FALSE;
    const WCHAR *p;

    *out_cands = NULL;
    *out_count = 0;
    if (raw)
    {
        for (p = raw; *p; p++)
            if (*p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' && *p != ';')
            {
                has_non_ws = TRUE;
                break;
            }
    }
    if (!has_non_ws)
        return append_candidate( out_cands, out_count, NULL, 0 );

    if (!parse_pac_candidates_pass( raw, FALSE, out_cands, out_count, &saw_dead ))
        return FALSE;
    if (!*out_count && saw_dead)
        return parse_pac_candidates_pass( raw, TRUE, out_cands, out_count, &saw_dead );
    return TRUE;
}

static BOOL get_proxy_for_url( struct session *session, const WCHAR *url,
                               WINHTTP_AUTOPROXY_OPTIONS *options, WINHTTP_PROXY_INFO *info,
                               DWORD timeout_ms, WCHAR **raw_resultW, BOOL *script_error );

static DWORD static_proxy_candidates( struct session *session, const WCHAR *hostname,
                                      INTERNET_PORT host_port, BOOL is_secure,
                                      struct proxy_candidate **out_cands, unsigned int *out_count )
{
    WCHAR *proxy_host = NULL;
    INTERNET_PORT proxy_port = 0;

    *out_cands = NULL;
    *out_count = 0;

    if (session->proxy_server && !should_bypass_proxy( session->proxy_bypass, hostname, host_port ))
    {
        SetLastError( ERROR_SUCCESS );
        if (select_proxy_for_protocol( session->proxy_server, is_secure, &proxy_host, &proxy_port ))
        {
            if (!append_candidate( out_cands, out_count, proxy_host, proxy_port ))
                return ERROR_OUTOFMEMORY;
            return ERROR_SUCCESS;
        }
        if (GetLastError() == ERROR_OUTOFMEMORY)
            return ERROR_OUTOFMEMORY;
    }
    if (!append_candidate( out_cands, out_count, NULL, 0 ))
        return ERROR_OUTOFMEMORY;
    return ERROR_SUCCESS;
}

DWORD resolve_request_proxies( struct request *request, BOOL is_secure,
                               struct proxy_candidate **out_cands, unsigned int *out_count )
{
    struct connect *connect = request->connect;
    struct session *session = connect->session;
    INTERNET_PORT host_port = connect->hostport ? connect->hostport : (is_secure ? 443 : 80);
    const WCHAR *scheme = is_secure ? L"https" : L"http";
    WCHAR *origin = NULL, *cached_raw = NULL;
    BOOL failed = FALSE, got_auto_result = FALSE, oom = FALSE;
    DWORD ret = ERROR_SUCCESS;

    *out_cands = NULL;
    *out_count = 0;

    if (!connect->hostname || !connect->hostname[0])
        return append_candidate( out_cands, out_count, NULL, 0 ) ? ERROR_SUCCESS : ERROR_OUTOFMEMORY;

    /* C5: loopback destinations never go to a PAC script or its proxy. */
    if (is_loopback_host( connect->hostname ))
        return append_candidate( out_cands, out_count, NULL, 0 ) ? ERROR_SUCCESS : ERROR_OUTOFMEMORY;

    if (!session->auto_config_url && !session->auto_detect)
        return static_proxy_candidates( session, connect->hostname, host_port, is_secure, out_cands, out_count );

    {
        BOOL ipv6 = wcschr( connect->hostname, ':' ) && connect->hostname[0] != '[';
        size_t olen = wcslen( scheme ) + 3 + wcslen( connect->hostname ) + (ipv6 ? 2 : 0) + 6 + 1;
        if (!(origin = malloc( olen * sizeof(WCHAR) )))
            return ERROR_OUTOFMEMORY;
        swprintf( origin, olen, ipv6 ? L"%s://[%s]:%u" : L"%s://%s:%u", scheme, connect->hostname, host_port );
    }

    lookup_pac_cache( session->auto_config_url, session->auto_detect, origin, &failed, &got_auto_result, &cached_raw, &oom );
    if (oom)
    {
        free( origin );
        return ERROR_OUTOFMEMORY;
    }

    if (!failed && !got_auto_result)
    {
        /* C5: for https, never pass path, query, or user info to the PAC script. */
        const WCHAR *path = (!is_secure && request->path) ? request->path : L"/";
        size_t ulen = wcslen( origin ) + wcslen( path ) + 1;
        WCHAR *url = malloc( ulen * sizeof(WCHAR) );
        WINHTTP_AUTOPROXY_OPTIONS opts;
        WINHTTP_PROXY_INFO info;
        WCHAR *rawW = NULL;
        BOOL ok = FALSE, script_error = FALSE;

        if (!url)
        {
            free( origin );
            return ERROR_OUTOFMEMORY;
        }

        memset( &opts, 0, sizeof(opts) );
        memset( &info, 0, sizeof(info) );
        if (session->auto_detect)
        {
            opts.dwFlags |= WINHTTP_AUTOPROXY_AUTO_DETECT;
            opts.dwAutoDetectFlags = WINHTTP_AUTO_DETECT_TYPE_DHCP | WINHTTP_AUTO_DETECT_TYPE_DNS_A;
        }
        if (session->auto_config_url)
        {
            opts.dwFlags |= WINHTTP_AUTOPROXY_CONFIG_URL;
            opts.lpszAutoConfigUrl = session->auto_config_url;
        }

        swprintf( url, ulen, L"%s%s", origin, path );
        /* Do not hold any lock while fetching or running the PAC script.
         * download_script opens its own NO_PROXY session, so no recursion. */
        ok = get_proxy_for_url( session, url, &opts, &info, AUTO_PROXY_TIMEOUT_MS, &rawW, &script_error );
        free( url );

        if (ok)
        {
            if (!rawW)
            {
                GlobalFree( info.lpszProxy );
                GlobalFree( info.lpszProxyBypass );
                free( origin );
                return ERROR_OUTOFMEMORY;
            }
            got_auto_result = TRUE;
            cached_raw = rawW;
            store_pac_result( session->auto_config_url, session->auto_detect, origin, rawW );
            GlobalFree( info.lpszProxy );
            GlobalFree( info.lpszProxyBypass );
        }
        else
        {
            DWORD err = GetLastError();
            free( rawW );
            if (err == ERROR_OUTOFMEMORY)
            {
                free( origin );
                return ERROR_OUTOFMEMORY;
            }
            WARN( "auto-proxy resolution failed for %s (err %lu, script_error %d); caching failure for 60s\n",
                  debugstr_w(origin), err, script_error );
            /* S8: config-wide failure (NULL origin) only for detection/download;
             * script errors are scoped to the failing origin. */
            store_pac_failure( session->auto_config_url, session->auto_detect, script_error ? origin : NULL );
        }
    }

    free( origin );

    if (got_auto_result)
    {
        if (!parse_pac_candidates( cached_raw, out_cands, out_count ))
            ret = ERROR_OUTOFMEMORY;
        free( cached_raw );
        return ret;
    }

    free( cached_raw );
    return static_proxy_candidates( session, connect->hostname, host_port, is_secure, out_cands, out_count );
}

/***********************************************************************
 *          WinHttpConnect (winhttp.@)
 */
HINTERNET WINAPI WinHttpConnect( HINTERNET hsession, const WCHAR *server, INTERNET_PORT port, DWORD reserved )
{
    struct connect *connect;
    struct session *session;
    HINTERNET hconnect = NULL;

    TRACE( "%p, %s, %u, %#lx\n", hsession, debugstr_w(server), port, reserved );

    if (!server)
    {
        SetLastError( ERROR_INVALID_PARAMETER );
        return NULL;
    }
    if (!(session = (struct session *)grab_object( hsession )))
    {
        SetLastError( ERROR_INVALID_HANDLE );
        return NULL;
    }
    if (session->hdr.type != WINHTTP_HANDLE_TYPE_SESSION)
    {
        release_object( &session->hdr );
        SetLastError( ERROR_WINHTTP_INCORRECT_HANDLE_TYPE );
        return NULL;
    }
    if (!(connect = calloc( 1, sizeof(*connect) )))
    {
        release_object( &session->hdr );
        return NULL;
    }
    connect->hdr.type = WINHTTP_HANDLE_TYPE_CONNECT;
    connect->hdr.vtbl = &connect_vtbl;
    connect->hdr.refs = 1;
    connect->hdr.flags = session->hdr.flags;
    connect->hdr.callback = session->hdr.callback;
    connect->hdr.notify_mask = session->hdr.notify_mask;
    connect->hdr.context = session->hdr.context;
    connect->hdr.redirect_policy = session->hdr.redirect_policy;
    connect->hdr.decompression = session->hdr.decompression;

    addref_object( &session->hdr );
    connect->session = session;

    if (!(connect->hostname = wcsdup( server ))) goto end;
    connect->hostport = port;
    if (!set_server_for_hostname( connect, server, port )) goto end;

    if ((hconnect = alloc_handle( &connect->hdr )))
    {
        send_callback( &session->hdr, WINHTTP_CALLBACK_STATUS_HANDLE_CREATED, &hconnect, sizeof(hconnect) );
    }

end:
    release_object( &connect->hdr );
    release_object( &session->hdr );
    TRACE("returning %p\n", hconnect);
    if (hconnect) SetLastError( ERROR_SUCCESS );
    return hconnect;
}

static void request_destroy( struct object_header *hdr )
{
    struct request *request = (struct request *)hdr;
    unsigned int i, j;

    TRACE("%p\n", request);

    stop_queue( &request->queue );
    release_object( &request->connect->hdr );

    if (request->cred_handle_initialized) FreeCredentialsHandle( &request->cred_handle );
    CertFreeCertificateContext( request->server_cert );
    CertFreeCertificateContext( request->client_cert );

    destroy_authinfo( request->authinfo );
    destroy_authinfo( request->proxy_authinfo );

    free( request->verb );
    free( request->path );
    free( request->version );
    free( request->username );
    free( request->password );
    free( request->reply );
    free( request->raw_headers );
    free( request->cookies );
    free( request->status_text );
    for (i = 0; i < request->num_headers; i++)
    {
        free( request->headers[i].field );
        free( request->headers[i].value );
    }
    free( request->headers );
    for (i = 0; i < TARGET_MAX; i++)
    {
        for (j = 0; j < SCHEME_MAX; j++)
        {
            free( request->creds[i][j].username );
            free( request->creds[i][j].password );
        }
    }

    destroy_data_stream( request->data_stream );
    free( request->proxy_server );
    free( request );
}

static BOOL return_string_option( WCHAR *buffer, const WCHAR *str, LPDWORD buflen )
{
    int len = sizeof(WCHAR);
    if (str) len += lstrlenW( str ) * sizeof(WCHAR);
    if (buffer && *buflen >= len)
    {
        if (str) memcpy( buffer, str, len );
        len -= sizeof(WCHAR);
        buffer[len / sizeof(WCHAR)] = 0;
        *buflen = len;
        return TRUE;
    }
    else
    {
        *buflen = len;
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
}

static WCHAR *blob_to_str( DWORD encoding, CERT_NAME_BLOB *blob )
{
    WCHAR *ret;
    DWORD size, format = CERT_SIMPLE_NAME_STR | CERT_NAME_STR_CRLF_FLAG;

    size = CertNameToStrW( encoding, blob, format, NULL, 0 );
    if ((ret = LocalAlloc( 0, size * sizeof(WCHAR) )))
        CertNameToStrW( encoding, blob, format, ret, size );

    return ret;
}

static BOOL copy_sockaddr( const struct sockaddr *addr, SOCKADDR_STORAGE *addr_storage )
{
    switch (addr->sa_family)
    {
    case AF_INET:
    {
        struct sockaddr_in *addr_in = (struct sockaddr_in *)addr_storage;

        memcpy( addr_in, addr, sizeof(*addr_in) );
        memset( addr_in + 1, 0, sizeof(*addr_storage) - sizeof(*addr_in) );
        return TRUE;
    }
    case AF_INET6:
    {
        struct sockaddr_in6 *addr_in6 = (struct sockaddr_in6 *)addr_storage;

        memcpy( addr_in6, addr, sizeof(*addr_in6) );
        memset( addr_in6 + 1, 0, sizeof(*addr_storage) - sizeof(*addr_in6) );
        return TRUE;
    }
    default:
        ERR("unhandled family %u\n", addr->sa_family);
        return FALSE;
    }
}

static WCHAR *build_url( struct request *request )
{
    URL_COMPONENTS uc;
    DWORD len = 0;
    WCHAR *ret;

    memset( &uc, 0, sizeof(uc) );
    uc.dwStructSize = sizeof(uc);
    uc.nScheme = (request->hdr.flags & WINHTTP_FLAG_SECURE) ? INTERNET_SCHEME_HTTPS : INTERNET_SCHEME_HTTP;
    uc.lpszHostName = request->connect->hostname;
    uc.dwHostNameLength = wcslen( uc.lpszHostName );
    uc.nPort = request->connect->hostport;
    uc.lpszUserName = request->username;
    uc.dwUserNameLength = request->username ? wcslen( request->username ) : 0;
    uc.lpszPassword = request->password;
    uc.dwPasswordLength = request->password ? wcslen( request->password ) : 0;
    uc.lpszUrlPath = request->path;
    uc.dwUrlPathLength = wcslen( uc.lpszUrlPath );

    WinHttpCreateUrl( &uc, 0, NULL, &len );
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || !(ret = malloc( len * sizeof(WCHAR) ))) return NULL;

    if (WinHttpCreateUrl( &uc, 0, ret, &len )) return ret;
    free( ret );
    return NULL;
}

static BOOL request_query_option( struct object_header *hdr, DWORD option, void *buffer, DWORD *buflen )
{
    struct request *request = (struct request *)hdr;

    switch (option)
    {
    case WINHTTP_OPTION_PARENT_HANDLE:
    {
        if (!validate_buffer( buffer, buflen, sizeof(HINTERNET) )) return FALSE;

        *(HINTERNET *)buffer = request->connect->hdr.handle;
        *buflen = sizeof(HINTERNET);
        return TRUE;
    }
    case WINHTTP_OPTION_WINE_PROXY_REFUSED:
    {
        if (!validate_buffer( buffer, buflen, sizeof(BOOL) )) return FALSE;

        *(BOOL *)buffer = request->proxy_refused;
        *buflen = sizeof(BOOL);
        return TRUE;
    }
    case WINHTTP_OPTION_SECURITY_FLAGS:
    {
        DWORD flags;
        int bits;

        if (!validate_buffer( buffer, buflen, sizeof(flags) )) return FALSE;

        flags = request->security_flags;
        if (request->netconn)
        {
            bits = netconn_get_cipher_strength( request->netconn );
            if (bits >= 128)
                flags |= SECURITY_FLAG_STRENGTH_STRONG;
            else if (bits >= 56)
                flags |= SECURITY_FLAG_STRENGTH_MEDIUM;
            else
                flags |= SECURITY_FLAG_STRENGTH_WEAK;
        }
        *(DWORD *)buffer = flags;
        *buflen = sizeof(flags);
        return TRUE;
    }
    case WINHTTP_OPTION_SECURITY_INFO:
    {
        WINHTTP_SECURITY_INFO *info = (WINHTTP_SECURITY_INFO *)buffer;
        SECURITY_STATUS res;

        if (!validate_buffer( buffer, buflen, sizeof(WINHTTP_SECURITY_INFO) )) return FALSE;

        memset(info, 0 , sizeof(WINHTTP_SECURITY_INFO));
        if (!request->netconn || !request->netconn->secure) return TRUE;
        res = QueryContextAttributesW( &request->netconn->ssl_ctx, SECPKG_ATTR_CONNECTION_INFO,
                                      (void*)&info->ConnectionInfo );
        if(res != SEC_E_OK)
            WARN( "QueryContextAttributesW failed: %#lx\n", res );
        res = QueryContextAttributesW( &request->netconn->ssl_ctx, SECPKG_ATTR_CIPHER_INFO, (void*)&info->CipherInfo );
        if(res != SEC_E_OK)
            WARN( "QueryContextAttributesW failed: %#lx\n", res );
        return TRUE;
    }
    case WINHTTP_OPTION_SERVER_CERT_CONTEXT:
    {
        const CERT_CONTEXT *cert;

        if (!validate_buffer( buffer, buflen, sizeof(cert) )) return FALSE;

        if (!(cert = CertDuplicateCertificateContext( request->server_cert ))) return FALSE;
        *(CERT_CONTEXT **)buffer = (CERT_CONTEXT *)cert;
        *buflen = sizeof(cert);
        return TRUE;
    }
    case WINHTTP_OPTION_SERVER_CERT_CHAIN_CONTEXT:
    {
        const CERT_CHAIN_CONTEXT *chain;

        if (!validate_buffer( buffer, buflen, sizeof(chain) )) return FALSE;
        if (!request->netconn || !request->netconn->chain)
        {
            SetLastError( ERROR_WINHTTP_INCORRECT_HANDLE_STATE );
            *(CERT_CHAIN_CONTEXT **)buffer = NULL;
            return FALSE;
        }
        if (!(chain = CertDuplicateCertificateChain( request->netconn->chain ))) return FALSE;
        *(const CERT_CHAIN_CONTEXT **)buffer = chain;
        *buflen = sizeof(chain);
        return TRUE;
    }
    case WINHTTP_OPTION_SECURITY_CERTIFICATE_STRUCT:
    {
        const CERT_CONTEXT *cert = request->server_cert;
        const CRYPT_OID_INFO *oidInfo;
        WINHTTP_CERTIFICATE_INFO *ci = buffer;

        FIXME("partial stub\n");

        if (!validate_buffer( buffer, buflen, sizeof(*ci) ) || !cert) return FALSE;

        ci->ftExpiry = cert->pCertInfo->NotAfter;
        ci->ftStart  = cert->pCertInfo->NotBefore;
        ci->lpszSubjectInfo = blob_to_str( cert->dwCertEncodingType, &cert->pCertInfo->Subject );
        ci->lpszIssuerInfo  = blob_to_str( cert->dwCertEncodingType, &cert->pCertInfo->Issuer );
        ci->lpszProtocolName      = NULL;
        oidInfo = CryptFindOIDInfo( CRYPT_OID_INFO_OID_KEY, cert->pCertInfo->SignatureAlgorithm.pszObjId, 0 );
        if (oidInfo)
            ci->lpszSignatureAlgName = (LPWSTR)oidInfo->pwszName;
        else
            ci->lpszSignatureAlgName  = NULL;
        ci->lpszEncryptionAlgName = NULL;
        ci->dwKeySize = request->netconn ? netconn_get_cipher_strength( request->netconn ) : 0;

        *buflen = sizeof(*ci);
        return TRUE;
    }
    case WINHTTP_OPTION_SECURITY_KEY_BITNESS:
    {
        if (!validate_buffer( buffer, buflen, sizeof(DWORD) )) return FALSE;

        *(DWORD *)buffer = request->netconn ? netconn_get_cipher_strength( request->netconn ) : 0;
        *buflen = sizeof(DWORD);
        return TRUE;
    }
    case WINHTTP_OPTION_CONNECTION_INFO:
    {
        WINHTTP_CONNECTION_INFO *info = buffer;
        struct sockaddr local;
        socklen_t len = sizeof(local);
        const struct sockaddr *remote = (const struct sockaddr *)&request->connect->sockaddr;

        if (!validate_buffer( buffer, buflen, sizeof(*info) )) return FALSE;

        if (!request->netconn)
        {
            SetLastError( ERROR_WINHTTP_INCORRECT_HANDLE_STATE );
            return FALSE;
        }
        if (getsockname( request->netconn->socket, &local, &len )) return FALSE;
        if (!copy_sockaddr( &local, &info->LocalAddress )) return FALSE;
        if (!copy_sockaddr( remote, &info->RemoteAddress )) return FALSE;
        info->cbSize = sizeof(*info);
        return TRUE;
    }
    case WINHTTP_OPTION_SERVER_CBT:
    {
        SecPkgContext_Bindings cbt, *cbt_dest;
        SECURITY_STATUS status;
        DWORD size;

        if (!request->netconn || !request->netconn->secure)
        {
            SetLastError( ERROR_WINHTTP_INCORRECT_HANDLE_STATE );
            return FALSE;
        }
        status = QueryContextAttributesW( &request->netconn->ssl_ctx, SECPKG_ATTR_ENDPOINT_BINDINGS, (void *)&cbt );
        if (status != SEC_E_OK) return FALSE;

        size = sizeof(cbt) + cbt.BindingsLength;
        if (!validate_buffer( buffer, buflen, size ))
        {
            FreeContextBuffer( cbt.Bindings );
            return FALSE;
        }
        cbt_dest = (SecPkgContext_Bindings *)buffer;
        memcpy( cbt_dest, &cbt, sizeof(cbt) );
        cbt_dest->Bindings = (SEC_CHANNEL_BINDINGS *)(cbt_dest + 1);
        memcpy( cbt_dest->Bindings, cbt.Bindings, cbt.BindingsLength );
        *buflen = size;

        FreeContextBuffer( cbt.Bindings );
        return TRUE;
    }
    case WINHTTP_OPTION_RESOLVE_TIMEOUT:
        if (!validate_buffer( buffer, buflen, sizeof(DWORD) )) return FALSE;

        *(DWORD *)buffer = request->resolve_timeout;
        *buflen = sizeof(DWORD);
        return TRUE;

    case WINHTTP_OPTION_CONNECT_TIMEOUT:
        if (!validate_buffer( buffer, buflen, sizeof(DWORD) )) return FALSE;

        *(DWORD *)buffer = request->connect_timeout;
        *buflen = sizeof(DWORD);
        return TRUE;

    case WINHTTP_OPTION_SEND_TIMEOUT:
        if (!validate_buffer( buffer, buflen, sizeof(DWORD) )) return FALSE;

        *(DWORD *)buffer = request->send_timeout;
        *buflen = sizeof(DWORD);
        return TRUE;

    case WINHTTP_OPTION_RECEIVE_TIMEOUT:
        if (!validate_buffer( buffer, buflen, sizeof(DWORD) )) return FALSE;

        *(DWORD *)buffer = request->receive_timeout;
        *buflen = sizeof(DWORD);
        return TRUE;

    case WINHTTP_OPTION_RECEIVE_RESPONSE_TIMEOUT:
        if (!validate_buffer( buffer, buflen, sizeof(DWORD) )) return FALSE;

        *(DWORD *)buffer = request->receive_response_timeout;
        *buflen = sizeof(DWORD);
        return TRUE;

    case WINHTTP_OPTION_USERNAME:
        return return_string_option( buffer, request->username, buflen );

    case WINHTTP_OPTION_PASSWORD:
        return return_string_option( buffer, request->password, buflen );

    case WINHTTP_OPTION_PROXY_USERNAME:
        return return_string_option( buffer, request->connect->session->proxy_username, buflen );

    case WINHTTP_OPTION_PROXY_PASSWORD:
        return return_string_option( buffer, request->connect->session->proxy_password, buflen );

    case WINHTTP_OPTION_MAX_HTTP_AUTOMATIC_REDIRECTS:
        if (!validate_buffer( buffer, buflen, sizeof(DWORD) )) return FALSE;

        *(DWORD *)buffer = request->max_redirects;
        *buflen = sizeof(DWORD);
        return TRUE;

    case WINHTTP_OPTION_HTTP_PROTOCOL_USED:
        if (!validate_buffer( buffer, buflen, sizeof(DWORD) )) return FALSE;

        FIXME("WINHTTP_OPTION_HTTP_PROTOCOL_USED\n");
        *(DWORD *)buffer = 0;
        *buflen = sizeof(DWORD);
        return TRUE;

    case WINHTTP_OPTION_WEB_SOCKET_RECEIVE_BUFFER_SIZE:
        if (!validate_buffer( buffer, buflen, sizeof(DWORD) )) return FALSE;

        *(DWORD *)buffer = request->websocket_receive_buffer_size;
        *buflen = sizeof(DWORD);
        return TRUE;

    case WINHTTP_OPTION_WEB_SOCKET_SEND_BUFFER_SIZE:
        if (!validate_buffer( buffer, buflen, sizeof(DWORD) )) return FALSE;

        *(DWORD *)buffer = request->websocket_set_send_buffer_size;
        *buflen = sizeof(DWORD);
        return TRUE;

    case WINHTTP_OPTION_URL:
    {
        WCHAR *url;
        BOOL ret;

        if (!(url = build_url( request ))) return FALSE;
        ret = return_string_option( buffer, url, buflen );
        free( url );
        return ret;
    }

    default:
        FIXME( "unimplemented option %lu\n", option );
        SetLastError( ERROR_INVALID_PARAMETER );
        return FALSE;
    }
}

static WCHAR *buffer_to_str( WCHAR *buffer, DWORD buflen )
{
    WCHAR *ret;
    if ((ret = malloc( (buflen + 1) * sizeof(WCHAR))))
    {
        memcpy( ret, buffer, buflen * sizeof(WCHAR) );
        ret[buflen] = 0;
        return ret;
    }
    SetLastError( ERROR_OUTOFMEMORY );
    return NULL;
}

static BOOL request_set_option( struct object_header *hdr, DWORD option, void *buffer, DWORD buflen )
{
    struct request *request = (struct request *)hdr;

    switch (option)
    {
    case WINHTTP_OPTION_PROXY:
    {
        WINHTTP_PROXY_INFO *pi = buffer;

        if (buflen != sizeof(*pi))
        {
            SetLastError( ERROR_INSUFFICIENT_BUFFER );
            return FALSE;
        }
        FIXME( "dwAccessType %lu lpszProxy %s lpszProxyBypass %s\n", pi->dwAccessType, debugstr_w(pi->lpszProxy),
               debugstr_w(pi->lpszProxyBypass) );
        return TRUE;
    }
    case WINHTTP_OPTION_DISABLE_FEATURE:
    {
        if (buflen != sizeof(hdr->disable_flags))
        {
            SetLastError( ERROR_INSUFFICIENT_BUFFER );
            return FALSE;
        }
        hdr->disable_flags |= *(DWORD *)buffer;
        TRACE( "disable_flags %#lx\n", hdr->disable_flags );
        return TRUE;
    }
    case WINHTTP_OPTION_AUTOLOGON_POLICY:
    {
        if (buflen != sizeof(hdr->logon_policy))
        {
            SetLastError( ERROR_INSUFFICIENT_BUFFER );
            return FALSE;
        }
        hdr->logon_policy = *(DWORD *)buffer;
        TRACE( "logon_policy %#lx\n", hdr->logon_policy );
        return TRUE;
    }
    case WINHTTP_OPTION_REDIRECT_POLICY:
    {
        if (buflen != sizeof(hdr->redirect_policy))
        {
            SetLastError( ERROR_INSUFFICIENT_BUFFER );
            return FALSE;
        }
        hdr->redirect_policy = *(DWORD *)buffer;
        TRACE( "redirect_policy %#lx\n", hdr->redirect_policy );
        return TRUE;
    }
    case WINHTTP_OPTION_SECURITY_FLAGS:
    {
        DWORD flags;
        static const DWORD accepted = SECURITY_FLAG_IGNORE_CERT_CN_INVALID   |
                                      SECURITY_FLAG_IGNORE_CERT_DATE_INVALID |
                                      SECURITY_FLAG_IGNORE_UNKNOWN_CA        |
                                      SECURITY_FLAG_IGNORE_CERT_WRONG_USAGE;

        if (buflen < sizeof(flags))
        {
            SetLastError( ERROR_INSUFFICIENT_BUFFER );
            return FALSE;
        }
        flags = *(DWORD *)buffer;
        if (flags && (flags & ~accepted))
        {
            SetLastError( ERROR_INVALID_PARAMETER );
            return FALSE;
        }
        request->security_flags = flags;
        TRACE( "security_flags %#lx\n", flags );
        return TRUE;
    }
    case WINHTTP_OPTION_RESOLVE_TIMEOUT:
        if (buflen != sizeof(request->resolve_timeout))
        {
            SetLastError( ERROR_INSUFFICIENT_BUFFER );
            return FALSE;
        }
        request->resolve_timeout = *(DWORD *)buffer;
        TRACE( "resolve_timeout %u\n", request->resolve_timeout );
        return TRUE;

    case WINHTTP_OPTION_CONNECT_TIMEOUT:
        if (buflen != sizeof(request->connect_timeout))
        {
            SetLastError( ERROR_INSUFFICIENT_BUFFER );
            return FALSE;
        }
        request->connect_timeout = *(DWORD *)buffer;
        TRACE( "connect_timeout %u\n", request->connect_timeout );
        return TRUE;

    case WINHTTP_OPTION_SEND_TIMEOUT:
        if (buflen != sizeof(request->send_timeout))
        {
            SetLastError( ERROR_INSUFFICIENT_BUFFER );
            return FALSE;
        }
        request->send_timeout = *(DWORD *)buffer;
        TRACE( "send_timeout %u\n", request->send_timeout );
        return TRUE;

    case WINHTTP_OPTION_RECEIVE_TIMEOUT:
        if (buflen != sizeof(request->receive_timeout))
        {
            SetLastError( ERROR_INSUFFICIENT_BUFFER );
            return FALSE;
        }
        request->receive_timeout = *(DWORD *)buffer;
        TRACE( "receive_timeout %u\n", request->receive_timeout );
        return TRUE;

    case WINHTTP_OPTION_RECEIVE_RESPONSE_TIMEOUT:
        if (buflen != sizeof(request->receive_response_timeout))
        {
            SetLastError( ERROR_INSUFFICIENT_BUFFER );
            return FALSE;
        }
        request->receive_response_timeout = *(DWORD *)buffer;
        TRACE( "receive_response_timeout %u\n", request->receive_response_timeout );
        return TRUE;

    case WINHTTP_OPTION_USERNAME:
        free( request->username );
        if (!(request->username = buffer_to_str( buffer, buflen ))) return FALSE;
        TRACE( "username %s\n", debugstr_w(request->username) );
        return TRUE;

    case WINHTTP_OPTION_PASSWORD:
        free( request->password );
        if (!(request->password = buffer_to_str( buffer, buflen ))) return FALSE;
        return TRUE;

    case WINHTTP_OPTION_PROXY_USERNAME:
    {
        struct session *session = request->connect->session;

        free( session->proxy_username );
        if (!(session->proxy_username = buffer_to_str( buffer, buflen ))) return FALSE;
        TRACE( "proxy_username %s\n", debugstr_w(session->proxy_username) );
        return TRUE;
    }
    case WINHTTP_OPTION_PROXY_PASSWORD:
    {
        struct session *session = request->connect->session;

        free( session->proxy_password );
        if (!(session->proxy_password = buffer_to_str( buffer, buflen ))) return FALSE;
        return TRUE;
    }
    case WINHTTP_OPTION_CLIENT_CERT_CONTEXT:
    {
        const CERT_CONTEXT *cert;

        if (!(hdr->flags & WINHTTP_FLAG_SECURE))
        {
            SetLastError( ERROR_WINHTTP_INCORRECT_HANDLE_STATE );
            return FALSE;
        }
        if (!buffer)
        {
            CertFreeCertificateContext( request->client_cert );
            request->client_cert = NULL;
            request->no_client_cert = TRUE;
        }
        else if (buflen >= sizeof(*cert))
        {
            if (!(cert = CertDuplicateCertificateContext( buffer ))) return FALSE;
            CertFreeCertificateContext( request->client_cert );
            request->client_cert = cert;
            request->no_client_cert = FALSE;
        }
        else
        {
            SetLastError( ERROR_INVALID_PARAMETER );
            return FALSE;
        }
        if (request->cred_handle_initialized)
        {
            FreeCredentialsHandle( &request->cred_handle );
            request->cred_handle_initialized = FALSE;
        }
        TRACE( "client_cert %p\n", request->client_cert );
        return TRUE;
    }
    case WINHTTP_OPTION_ENABLE_FEATURE:
        if (buflen == sizeof( DWORD ) && *(DWORD *)buffer == WINHTTP_ENABLE_SSL_REVOCATION)
        {
            request->check_revocation = TRUE;
            TRACE( "SSL revocation enabled\n" );
            SetLastError( NO_ERROR );
            return TRUE;
        }
        else
        {
            SetLastError( ERROR_INVALID_PARAMETER );
            return FALSE;
        }

    case WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET:
        request->flags |= REQUEST_FLAG_WEBSOCKET_UPGRADE;
        TRACE( "enabled upgrade to web socket\n" );
        return TRUE;

    case WINHTTP_OPTION_CONNECT_RETRIES:
        if (buflen != sizeof(DWORD))
        {
            SetLastError( ERROR_INVALID_PARAMETER );
            return FALSE;
        }
        FIXME( "WINHTTP_OPTION_CONNECT_RETRIES %lu\n", *(DWORD *)buffer );
        return TRUE;

    case WINHTTP_OPTION_MAX_HTTP_AUTOMATIC_REDIRECTS:
        if (buflen != sizeof(request->max_redirects))
        {
            SetLastError( ERROR_INVALID_PARAMETER );
            return FALSE;
        }
        request->max_redirects = *(DWORD *)buffer;
        TRACE( "max_redirects %lu\n", request->max_redirects );
        SetLastError(NO_ERROR);
        return TRUE;

    case WINHTTP_OPTION_MAX_RESPONSE_HEADER_SIZE:
        if (buflen != sizeof(DWORD))
        {
            SetLastError( ERROR_INVALID_PARAMETER );
            return FALSE;
        }
        FIXME("WINHTTP_OPTION_MAX_RESPONSE_HEADER_SIZE %#lx\n", *(DWORD *)buffer );
        return TRUE;

    case WINHTTP_OPTION_MAX_RESPONSE_DRAIN_SIZE:
        if (buflen != sizeof(DWORD))
        {
            SetLastError( ERROR_INVALID_PARAMETER );
            return FALSE;
        }
        FIXME("WINHTTP_OPTION_MAX_RESPONSE_DRAIN_SIZE %#lx\n", *(DWORD *)buffer );
        return TRUE;

    case WINHTTP_OPTION_ENABLE_HTTP_PROTOCOL:
        if (buflen != sizeof(DWORD))
        {
            SetLastError( ERROR_INVALID_PARAMETER );
            return FALSE;
        }
        FIXME( "WINHTTP_OPTION_ENABLE_HTTP_PROTOCOL %#lx\n", *(DWORD *)buffer );
        return TRUE;

    case WINHTTP_OPTION_WEB_SOCKET_RECEIVE_BUFFER_SIZE:
    {
        if (buflen != sizeof(request->websocket_receive_buffer_size))
        {
            SetLastError( ERROR_INSUFFICIENT_BUFFER );
            return FALSE;
        }
        WARN( "currently has no effect\n" );
        request->websocket_receive_buffer_size = *(DWORD *)buffer;
        TRACE( "websocket_receive_buffer_size %u\n", request->websocket_receive_buffer_size);
        return TRUE;
    }
    case WINHTTP_OPTION_WEB_SOCKET_SEND_BUFFER_SIZE:
    {
        if (buflen != sizeof(request->websocket_set_send_buffer_size))
        {
            SetLastError( ERROR_INSUFFICIENT_BUFFER );
            return FALSE;
        }
        request->websocket_set_send_buffer_size = *(DWORD *)buffer;
        TRACE( "websocket_set_send_buffer_size %u\n", request->websocket_set_send_buffer_size);
        return TRUE;
    }
    case WINHTTP_OPTION_DECOMPRESSION:
    {
        DWORD decompression;

        if (buflen != sizeof(decompression))
        {
            SetLastError( ERROR_INSUFFICIENT_BUFFER );
            return FALSE;
        }
        decompression = *(DWORD *)buffer;
        if (decompression & ~WINHTTP_DECOMPRESSION_FLAG_ALL)
        {
            FIXME( "unknown compression types %lx\n", decompression );
            return FALSE;
        }
        TRACE( "decompression %#lx\n", decompression );
        request->hdr.decompression = decompression;
        return TRUE;
    }
    case WINHTTP_OPTION_WINE_PRE_SEND_CHECK:
    {
        if (!buflen)
        {
            request->pre_send_check.cb = NULL;
            request->pre_send_check.ctx = NULL;
            return TRUE;
        }
        if (buflen != sizeof(request->pre_send_check))
        {
            SetLastError( ERROR_INSUFFICIENT_BUFFER );
            return FALSE;
        }
        request->pre_send_check = *(struct wine_winhttp_pre_send_check *)buffer;
        return TRUE;
    }
    default:
        FIXME( "unimplemented option %lu\n", option );
        SetLastError( ERROR_WINHTTP_INVALID_OPTION );
        return FALSE;
    }
}

static const struct object_vtbl request_vtbl =
{
    NULL,
    request_destroy,
    request_query_option,
    request_set_option
};

static BOOL add_accept_types_header( struct request *request, const WCHAR **types )
{
    static const DWORD flags = WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_COALESCE_WITH_COMMA;

    if (!types) return TRUE;
    while (*types)
    {
        if (process_header( request, L"Accept", *types, flags, TRUE )) return FALSE;
        types++;
    }
    return TRUE;
}

static WCHAR *get_request_path( const WCHAR *object )
{
    int len = object ? lstrlenW(object) : 0;
    WCHAR *p, *ret;

    if (!object || object[0] != '/') len++;
    if (!(p = ret = malloc( (len + 1) * sizeof(WCHAR) ))) return NULL;
    if (!object || object[0] != '/') *p++ = '/';
    if (object) lstrcpyW( p, object );
    ret[len] = 0;
    return ret;
}

/***********************************************************************
 *          WinHttpOpenRequest (winhttp.@)
 */
HINTERNET WINAPI WinHttpOpenRequest( HINTERNET hconnect, const WCHAR *verb, const WCHAR *object, const WCHAR *version,
                                     const WCHAR *referrer, const WCHAR **types, DWORD flags )
{
    static const DWORD supported_flags = WINHTTP_FLAG_ESCAPE_PERCENT | WINHTTP_FLAG_ESCAPE_DISABLE |
                                         WINHTTP_FLAG_ESCAPE_DISABLE_QUERY | WINHTTP_FLAG_REFRESH |
                                         WINHTTP_FLAG_SECURE;
    struct request *request;
    struct connect *connect;
    HINTERNET hrequest = NULL;

    TRACE( "%p, %s, %s, %s, %s, %p, %#lx\n", hconnect, debugstr_w(verb), debugstr_w(object),
          debugstr_w(version), debugstr_w(referrer), types, flags );
    if (flags & ~supported_flags) FIXME( "flags %lx not supported\n", flags );

    if (types && TRACE_ON(winhttp))
    {
        const WCHAR **iter;
        TRACE("accept types:\n");
        for (iter = types; *iter; iter++) TRACE("    %s\n", debugstr_w(*iter));
    }

    if (!(connect = (struct connect *)grab_object( hconnect )))
    {
        SetLastError( ERROR_INVALID_HANDLE );
        return NULL;
    }
    if (connect->hdr.type != WINHTTP_HANDLE_TYPE_CONNECT)
    {
        release_object( &connect->hdr );
        SetLastError( ERROR_WINHTTP_INCORRECT_HANDLE_TYPE );
        return NULL;
    }
    if (!(request = calloc( 1, sizeof(*request) )))
    {
        release_object( &connect->hdr );
        return NULL;
    }
    request->hdr.type = WINHTTP_HANDLE_TYPE_REQUEST;
    request->hdr.vtbl = &request_vtbl;
    request->hdr.refs = 1;
    request->hdr.flags = flags;
    request->hdr.callback = connect->hdr.callback;
    request->hdr.notify_mask = connect->hdr.notify_mask;
    request->hdr.context = connect->hdr.context;
    request->hdr.redirect_policy = connect->hdr.redirect_policy;
    request->hdr.decompression = connect->hdr.decompression;
    init_queue( &request->queue );

    addref_object( &connect->hdr );
    request->connect = connect;

    request->resolve_timeout = connect->session->resolve_timeout;
    request->connect_timeout = connect->session->connect_timeout;
    request->send_timeout = connect->session->send_timeout;
    request->receive_timeout = connect->session->receive_timeout;
    request->receive_response_timeout = connect->session->receive_response_timeout;
    request->max_redirects = 10;
    request->websocket_receive_buffer_size = connect->session->websocket_receive_buffer_size;
    request->websocket_send_buffer_size = connect->session->websocket_send_buffer_size;
    request->websocket_set_send_buffer_size = request->websocket_send_buffer_size;
    request->netconn_stream.data_stream.vtbl = &netconn_stream_vtbl;
    request->data_stream = &request->netconn_stream.data_stream;

    if (!verb || !verb[0]) verb = L"GET";
    if (!(request->verb = wcsdup( verb ))) goto end;
    if (!(request->path = get_request_path( object ))) goto end;

    if (!version || !version[0]) version = L"HTTP/1.1";
    if (!(request->version = wcsdup( version ))) goto end;
    if (!(add_accept_types_header( request, types ))) goto end;

    if ((hrequest = alloc_handle( &request->hdr )))
    {
        send_callback( &request->hdr, WINHTTP_CALLBACK_STATUS_HANDLE_CREATED, &hrequest, sizeof(hrequest) );
    }

end:
    release_object( &request->hdr );
    release_object( &connect->hdr );
    TRACE("returning %p\n", hrequest);
    if (hrequest) SetLastError( ERROR_SUCCESS );
    return hrequest;
}

/***********************************************************************
 *          WinHttpCloseHandle (winhttp.@)
 */
BOOL WINAPI WinHttpCloseHandle( HINTERNET handle )
{
    struct object_header *hdr;

    TRACE("%p\n", handle);

    if (!(hdr = grab_object( handle )))
    {
        SetLastError( ERROR_INVALID_HANDLE );
        return FALSE;
    }
    release_object( hdr );
    free_handle( handle );
    SetLastError( ERROR_SUCCESS );
    return TRUE;
}

static BOOL query_option( struct object_header *hdr, DWORD option, void *buffer, DWORD *buflen )
{
    BOOL ret = FALSE;

    if (!buflen)
    {
        SetLastError( ERROR_INVALID_PARAMETER );
        return FALSE;
    }

    switch (option)
    {
    case WINHTTP_OPTION_WORKER_THREAD_COUNT:
    {
        FIXME( "WINHTTP_OPTION_WORKER_THREAD_COUNT semi-stub.\n" );
        if (!validate_buffer( buffer, buflen, sizeof(DWORD) )) return FALSE;

        *(DWORD *)buffer = 0;
        *buflen = sizeof(DWORD);
        return TRUE;
    }
    case WINHTTP_OPTION_CONTEXT_VALUE:
    {
        if (!validate_buffer( buffer, buflen, sizeof(DWORD_PTR) )) return FALSE;

        *(DWORD_PTR *)buffer = hdr->context;
        *buflen = sizeof(DWORD_PTR);
        return TRUE;
    }
    case WINHTTP_OPTION_HTTP_VERSION:
    {
        HTTP_VERSION_INFO *info = buffer;

        FIXME( "WINHTTP_OPTION_HTTP_VERSION\n" );
        if (!validate_buffer( buffer, buflen, sizeof(*info) )) return FALSE;
        info->dwMajorVersion = 1;
        info->dwMinorVersion = 1;
        *buflen = sizeof(*info);
        return TRUE;
    }
    case WINHTTP_OPTION_CONNECT_RETRIES:
    {
        FIXME( "WINHTTP_OPTION_CONNECT_RETRIES\n" );
        if (!validate_buffer( buffer, buflen, sizeof(DWORD) )) return FALSE;

        *(DWORD *)buffer = 0;
        *buflen = sizeof(DWORD);
        return TRUE;
    }
    default:
        if (hdr->vtbl->query_option) ret = hdr->vtbl->query_option( hdr, option, buffer, buflen );
        else
        {
            FIXME( "unimplemented option %lu\n", option );
            SetLastError( ERROR_WINHTTP_INCORRECT_HANDLE_TYPE );
            return FALSE;
        }
        break;
    }
    return ret;
}

/***********************************************************************
 *          WinHttpQueryOption (winhttp.@)
 */
BOOL WINAPI WinHttpQueryOption( HINTERNET handle, DWORD option, void *buffer, DWORD *buflen )
{
    BOOL ret = FALSE;
    struct object_header *hdr;

    TRACE( "%p, %lu, %p, %p\n", handle, option, buffer, buflen );

    if (!(hdr = grab_object( handle )))
    {
        SetLastError( ERROR_INVALID_HANDLE );
        return FALSE;
    }

    ret = query_option( hdr, option, buffer, buflen );

    release_object( hdr );
    if (ret) SetLastError( ERROR_SUCCESS );
    return ret;
}

static BOOL set_option( struct object_header *hdr, DWORD option, void *buffer, DWORD buflen )
{
    BOOL ret = TRUE;

    if (!buffer && buflen)
    {
        SetLastError( ERROR_INVALID_PARAMETER );
        return FALSE;
    }

    switch (option)
    {
    case WINHTTP_OPTION_CONTEXT_VALUE:
    {
        if (buflen != sizeof(hdr->context))
        {
            SetLastError( ERROR_INSUFFICIENT_BUFFER );
            return FALSE;
        }
        hdr->context = *(DWORD_PTR *)buffer;
        return TRUE;
    }
    default:
        if (hdr->vtbl->set_option) ret = hdr->vtbl->set_option( hdr, option, buffer, buflen );
        else
        {
            FIXME( "unimplemented option %lu\n", option );
            SetLastError( ERROR_WINHTTP_INCORRECT_HANDLE_TYPE );
            return FALSE;
        }
        break;
    }
    return ret;
}

/***********************************************************************
 *          WinHttpSetOption (winhttp.@)
 */
BOOL WINAPI WinHttpSetOption( HINTERNET handle, DWORD option,  void *buffer, DWORD buflen )
{
    BOOL ret = FALSE;
    struct object_header *hdr;

    TRACE( "%p, %lu, %p, %lu\n", handle, option, buffer, buflen );

    if (!(hdr = grab_object( handle )))
    {
        SetLastError( ERROR_INVALID_HANDLE );
        return FALSE;
    }

    ret = set_option( hdr, option, buffer, buflen );

    release_object( hdr );
    if (ret) SetLastError( ERROR_SUCCESS );
    return ret;
}

static IP_ADAPTER_ADDRESSES *get_adapters(void)
{
    ULONG err, size = 1024, flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                                    GAA_FLAG_SKIP_DNS_SERVER | GAA_FLAG_SKIP_FRIENDLY_NAME;
    IP_ADAPTER_ADDRESSES *tmp, *ret;

    if (!(ret = malloc( size ))) return NULL;
    err = GetAdaptersAddresses( AF_UNSPEC, flags, NULL, ret, &size );
    while (err == ERROR_BUFFER_OVERFLOW)
    {
        if (!(tmp = realloc( ret, size ))) break;
        ret = tmp;
        err = GetAdaptersAddresses( AF_UNSPEC, flags, NULL, ret, &size );
    }
    if (err == ERROR_SUCCESS) return ret;
    free( ret );
    return NULL;
}

static WCHAR *detect_autoproxyconfig_url_dhcp(void)
{
    IP_ADAPTER_ADDRESSES *adapters, *ptr;
    DHCPCAPI_PARAMS_ARRAY send_params, recv_params;
    DHCPCAPI_PARAMS param;
    WCHAR name[MAX_ADAPTER_NAME_LENGTH + 1], *ret = NULL;
    DWORD err, size;
    BYTE *tmp, *buf = NULL;

    if (!(adapters = get_adapters())) return NULL;

    memset( &send_params, 0, sizeof(send_params) );
    memset( &param, 0, sizeof(param) );
    param.OptionId = OPTION_MSFT_IE_PROXY;
    recv_params.nParams = 1;
    recv_params.Params  = &param;

    for (ptr = adapters; ptr; ptr = ptr->Next)
    {
        MultiByteToWideChar( CP_ACP, 0, ptr->AdapterName, -1, name, ARRAY_SIZE(name) );
        TRACE( "adapter '%s' type %lu dhcpv4 enabled %d\n", wine_dbgstr_w(name), ptr->IfType, ptr->Dhcpv4Enabled );

        if (ptr->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
        /* FIXME: also skip adapters where DHCP is disabled */

        size = 256;
        if (!(buf = malloc( size ))) goto done;
        err = DhcpRequestParams( DHCPCAPI_REQUEST_SYNCHRONOUS, NULL, name, NULL, send_params, recv_params,
                                 buf, &size, NULL );
        while (err == ERROR_MORE_DATA)
        {
            if (!(tmp = realloc( buf, size ))) goto done;
            buf = tmp;
            err = DhcpRequestParams( DHCPCAPI_REQUEST_SYNCHRONOUS, NULL, name, NULL, send_params, recv_params,
                                     buf, &size, NULL );
        }
        if (err == ERROR_SUCCESS && param.nBytesData)
        {
            int len = MultiByteToWideChar( CP_ACP, 0, (const char *)param.Data, param.nBytesData, NULL, 0 );
            if ((ret = GlobalAlloc( 0, (len + 1) * sizeof(WCHAR) )))
            {
                MultiByteToWideChar( CP_ACP, 0,  (const char *)param.Data, param.nBytesData, ret, len );
                ret[len] = 0;
            }
            TRACE("returning %s\n", debugstr_w(ret));
            break;
        }
    }

done:
    free( buf );
    free( adapters );
    return ret;
}

static WCHAR *get_computer_name( COMPUTER_NAME_FORMAT format )
{
    WCHAR *ret;
    DWORD size = 0;

    GetComputerNameExW( format, NULL, &size );
    if (GetLastError() != ERROR_MORE_DATA) return NULL;
    if (!(ret = malloc( size * sizeof(WCHAR) ))) return NULL;
    if (!GetComputerNameExW( format, ret, &size ))
    {
        free( ret );
        return NULL;
    }
    return ret;
}

static BOOL is_domain_suffix( const WCHAR *domain, const WCHAR *suffix )
{
    int len_domain = wcslen( domain ), len_suffix = wcslen( suffix );

    if (len_suffix > len_domain) return FALSE;
    if (!wcsicmp( domain + len_domain - len_suffix, suffix )) return TRUE;
    return FALSE;
}

static int reverse_lookup( const struct sockaddr_storage *addr, WCHAR *hostname, size_t len )
{
    return GetNameInfoW( (const struct sockaddr *)addr, sizeof(*addr), hostname, len, NULL, 0, 0 );
}

static WCHAR *build_wpad_url( const WCHAR *hostname, const struct sockaddr_storage *addr )
{
    WCHAR name[NI_MAXHOST];
    WCHAR *ret;
    int len;

    if (!reverse_lookup( addr, name, ARRAY_SIZE(name) )) hostname = name;

    len = ARRAY_SIZE( L"http://" ) + wcslen( hostname ) + ARRAY_SIZE( L"/wpad.dat" );
    if (!(ret = GlobalAlloc( 0, len * sizeof(WCHAR) ))) return NULL;
    wcscpy( ret, L"http://" );
    wcscat( ret, hostname );
    wcscat( ret, L"/wpad.dat" );
    return ret;
}

static WCHAR *detect_autoproxyconfig_url_dns(void)
{
    WCHAR *fqdn, *domain, *p, *ret = NULL;

    if (!(fqdn = get_computer_name( ComputerNamePhysicalDnsFullyQualified ))) return NULL;
    if (!(domain = get_computer_name( ComputerNamePhysicalDnsDomain )))
    {
        free( fqdn );
        return NULL;
    }
    p = fqdn;
    while ((p = wcschr( p, '.' )) && is_domain_suffix( p + 1, domain ))
    {
        WCHAR *name;
        struct sockaddr_storage addr;

        if (!(name = malloc( sizeof(L"wpad") + wcslen(p) * sizeof(WCHAR) )))
        {
            free( fqdn );
            free( domain );
            return NULL;
        }
        wcscpy( name, L"wpad" );
        wcscat( name, p );
        if (!netconn_resolve( name, 0, AI_ALL | AI_DNS_ONLY, &addr, 5000 ))
        {
            if ((ret = build_wpad_url( name, &addr )))
            {
                TRACE("returning %s\n", debugstr_w(ret));
                free( name );
                break;
            }
        }
       free( name );
       p++;
    }
    free( domain );
    free( fqdn );
    return ret;
}

/***********************************************************************
 *          WinHttpDetectAutoProxyConfigUrl (winhttp.@)
 */
BOOL WINAPI WinHttpDetectAutoProxyConfigUrl( DWORD flags, WCHAR **url )
{
    static SRWLOCK apc_cache_lock = SRWLOCK_INIT;
    static BOOL dhcp_cache_valid, dns_cache_valid;
    static WCHAR *dhcp_apc_url, *dns_apc_url;
    static HANDLE notifyaddr_handle = INVALID_HANDLE_VALUE;
    static OVERLAPPED notifyaddr_ol;
    DWORD bytes;

    TRACE( "%#lx, %p\n", flags, url );

    if (!flags || !url)
    {
        SetLastError( ERROR_INVALID_PARAMETER );
        return FALSE;
    }
    *url = NULL;

    AcquireSRWLockExclusive( &apc_cache_lock );
    /* FIXME: use NotifyIpInterfaceChange once that's implemented */
    if (notifyaddr_handle == INVALID_HANDLE_VALUE)
        NotifyAddrChange( &notifyaddr_handle, &notifyaddr_ol );

    if ((notifyaddr_handle != INVALID_HANDLE_VALUE) &&
        GetOverlappedResult( notifyaddr_handle, &notifyaddr_ol, &bytes, FALSE ))
    {
        TRACE( "network config changed, invalidating cache\n" );
        dhcp_cache_valid = dns_cache_valid = FALSE;
        notifyaddr_handle = INVALID_HANDLE_VALUE;
        NotifyAddrChange( &notifyaddr_handle, &notifyaddr_ol );
    }

    if (flags & WINHTTP_AUTO_DETECT_TYPE_DHCP)
    {
        if (!dhcp_cache_valid)
        {
            GlobalFree( dhcp_apc_url );
            dhcp_apc_url = detect_autoproxyconfig_url_dhcp();
            dhcp_cache_valid = TRUE;
        }

        if (dhcp_apc_url)
        {
            *url = GlobalAlloc( 0, (wcslen( dhcp_apc_url ) + 1) * sizeof(WCHAR) );
            if (*url) wcscpy( *url, dhcp_apc_url );
        }
    }
    if ((flags & WINHTTP_AUTO_DETECT_TYPE_DNS_A) && !*url)
    {
        if (!dns_cache_valid)
        {
            GlobalFree( dns_apc_url );
            dns_apc_url = detect_autoproxyconfig_url_dns();
            dns_cache_valid = TRUE;
        }

        if (dns_apc_url)
        {
            *url = GlobalAlloc( 0, (wcslen( dns_apc_url ) + 1) * sizeof(WCHAR) );
            if (*url) wcscpy( *url, dns_apc_url );
        }
    }
    ReleaseSRWLockExclusive( &apc_cache_lock );

    if (!*url)
    {
        SetLastError( ERROR_WINHTTP_AUTODETECTION_FAILED );
        return FALSE;
    }
    SetLastError( ERROR_SUCCESS );
    return TRUE;
}

static const WCHAR path_connections[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Internet Settings\\Connections";

static const DWORD WINHTTP_SETTINGS_MAGIC = 0x18;
static const DWORD WININET_SETTINGS_MAGIC = 0x46;
static const DWORD PROXY_TYPE_DIRECT         = 1;
static const DWORD PROXY_TYPE_PROXY          = 2;
static const DWORD PROXY_USE_PAC_SCRIPT      = 4;
static const DWORD PROXY_AUTODETECT_SETTINGS = 8;

struct connection_settings_header
{
    DWORD magic;
    DWORD unknown; /* always zero? */
    DWORD flags;   /* one or more of PROXY_* */
};

static inline void copy_char_to_wchar_sz(const BYTE *src, DWORD len, WCHAR *dst)
{
    const BYTE *begin;

    for (begin = src; src - begin < len; src++, dst++)
        *dst = *src;
    *dst = 0;
}

/***********************************************************************
 *          WinHttpGetDefaultProxyConfiguration (winhttp.@)
 */
BOOL WINAPI WinHttpGetDefaultProxyConfiguration( WINHTTP_PROXY_INFO *info )
{
    LONG l;
    HKEY key;
    BOOL got_from_reg = FALSE, direct = TRUE;
    WCHAR *envproxy;

    TRACE("%p\n", info);

    l = RegOpenKeyExW( HKEY_LOCAL_MACHINE, path_connections, 0, KEY_READ, &key );
    if (!l)
    {
        DWORD type, size = 0;

        l = RegQueryValueExW( key, L"WinHttpSettings", NULL, &type, NULL, &size );
        if (!l && type == REG_BINARY &&
            size >= sizeof(struct connection_settings_header) + 2 * sizeof(DWORD))
        {
            BYTE *buf = malloc( size );

            if (buf)
            {
                struct connection_settings_header *hdr =
                    (struct connection_settings_header *)buf;
                DWORD *len = (DWORD *)(hdr + 1);

                l = RegQueryValueExW( key, L"WinHttpSettings", NULL, NULL, buf,
                    &size );
                if (!l && hdr->magic == WINHTTP_SETTINGS_MAGIC &&
                    hdr->unknown == 0)
                {
                    if (hdr->flags & PROXY_TYPE_PROXY)
                    {
                       BOOL sane = FALSE;
                       LPWSTR proxy = NULL;
                       LPWSTR proxy_bypass = NULL;

                        /* Sanity-check length of proxy string */
                        if ((BYTE *)len - buf + *len <= size)
                        {
                            sane = TRUE;
                            proxy = GlobalAlloc( 0, (*len + 1) * sizeof(WCHAR) );
                            if (proxy)
                                copy_char_to_wchar_sz( (BYTE *)(len + 1), *len, proxy );
                            len = (DWORD *)((BYTE *)(len + 1) + *len);
                        }
                        if (sane)
                        {
                            /* Sanity-check length of proxy bypass string */
                            if ((BYTE *)len - buf + *len <= size)
                            {
                                proxy_bypass = GlobalAlloc( 0, (*len + 1) * sizeof(WCHAR) );
                                if (proxy_bypass)
                                    copy_char_to_wchar_sz( (BYTE *)(len + 1), *len, proxy_bypass );
                            }
                            else
                            {
                                sane = FALSE;
                                GlobalFree( proxy );
                                proxy = NULL;
                            }
                        }
                        info->lpszProxy = proxy;
                        info->lpszProxyBypass = proxy_bypass;
                        if (sane)
                        {
                            got_from_reg = TRUE;
                            direct = FALSE;
                            info->dwAccessType =
                                WINHTTP_ACCESS_TYPE_NAMED_PROXY;
                            TRACE("http proxy (from registry) = %s, bypass = %s\n",
                                debugstr_w(info->lpszProxy),
                                debugstr_w(info->lpszProxyBypass));
                        }
                    }
                }
                free( buf );
            }
        }
        RegCloseKey( key );
    }
    if (!got_from_reg && (envproxy = _wgetenv( L"http_proxy" )))
    {
        WCHAR *colon, *http_proxy = NULL;

        if (!(colon = wcschr( envproxy, ':' ))) http_proxy = envproxy;
        else
        {
            if (*(colon + 1) == '/' && *(colon + 2) == '/')
            {
                /* It's a scheme, check that it's http */
                if (!wcsncmp( envproxy, L"http://", 7 )) http_proxy = envproxy + 7;
                else WARN("unsupported scheme in $http_proxy: %s\n", debugstr_w(envproxy));
            }
            else http_proxy = envproxy;
        }

        if (http_proxy && http_proxy[0])
        {
            direct = FALSE;
            info->dwAccessType = WINHTTP_ACCESS_TYPE_NAMED_PROXY;
            info->lpszProxy = GlobalAlloc( 0, (lstrlenW(http_proxy) + 1) * sizeof(WCHAR) );
            wcscpy( info->lpszProxy, http_proxy );
            info->lpszProxyBypass = NULL;
            TRACE("http proxy (from environment) = %s\n", debugstr_w(info->lpszProxy));
        }
    }
    if (direct)
    {
        info->dwAccessType    = WINHTTP_ACCESS_TYPE_NO_PROXY;
        info->lpszProxy       = NULL;
        info->lpszProxyBypass = NULL;
    }
    SetLastError( ERROR_SUCCESS );
    return TRUE;
}

static BOOL get_ie_proxy_config( WINHTTP_CURRENT_USER_IE_PROXY_CONFIG *config, BOOL *has_stored_settings )
{
    HKEY hkey = NULL;
    struct connection_settings_header *hdr = NULL;
    DWORD type, offset, len, size = 0;
    BOOL ret = FALSE;

    if (has_stored_settings) *has_stored_settings = FALSE;
    if (!config)
    {
        SetLastError( ERROR_INVALID_PARAMETER );
        return FALSE;
    }
    memset( config, 0, sizeof(*config) );
    config->fAutoDetect = TRUE;

    if (RegOpenKeyExW( HKEY_CURRENT_USER, path_connections, 0, KEY_READ, &hkey ) ||
        RegQueryValueExW( hkey, L"DefaultConnectionSettings", NULL, &type, NULL, &size ) ||
        type != REG_BINARY || size < sizeof(struct connection_settings_header))
    {
        ret = TRUE;
        goto done;
    }
    if (!(hdr = malloc( size ))) goto done;
    if (RegQueryValueExW( hkey, L"DefaultConnectionSettings", NULL, &type, (BYTE *)hdr, &size ) ||
        hdr->magic != WININET_SETTINGS_MAGIC)
    {
        ret = TRUE;
        goto done;
    }

    if (has_stored_settings) *has_stored_settings = TRUE;
    config->fAutoDetect = (hdr->flags & PROXY_AUTODETECT_SETTINGS) != 0;
    offset = sizeof(*hdr);
    if (offset + sizeof(DWORD) > size) goto done;
    len = *(DWORD *)((char *)hdr + offset);
    offset += sizeof(DWORD);
    if (len && hdr->flags & PROXY_TYPE_PROXY)
    {
        if (!(config->lpszProxy = GlobalAlloc( 0, (len + 1) * sizeof(WCHAR) ))) goto done;
        copy_char_to_wchar_sz( (const BYTE *)hdr + offset , len, config->lpszProxy );
    }
    offset += len;
    if (offset + sizeof(DWORD) > size) goto done;
    len = *(DWORD *)((char *)hdr + offset);
    offset += sizeof(DWORD);
    if (len && (hdr->flags & PROXY_TYPE_PROXY))
    {
        if (!(config->lpszProxyBypass = GlobalAlloc( 0, (len + 1) * sizeof(WCHAR) ))) goto done;
        copy_char_to_wchar_sz( (const BYTE *)hdr + offset , len, config->lpszProxyBypass );
    }
    offset += len;
    if (offset + sizeof(DWORD) > size) goto done;
    len = *(DWORD *)((char *)hdr + offset);
    offset += sizeof(DWORD);
    if (len && (hdr->flags & PROXY_USE_PAC_SCRIPT))
    {
        if (!(config->lpszAutoConfigUrl = GlobalAlloc( 0, (len + 1) * sizeof(WCHAR) ))) goto done;
        copy_char_to_wchar_sz( (const BYTE *)hdr + offset , len, config->lpszAutoConfigUrl );
    }
    ret = TRUE;

done:
    RegCloseKey( hkey );
    free( hdr );
    if (!ret)
    {
        GlobalFree( config->lpszAutoConfigUrl );
        config->lpszAutoConfigUrl = NULL;
        GlobalFree( config->lpszProxy );
        config->lpszProxy = NULL;
        GlobalFree( config->lpszProxyBypass );
        config->lpszProxyBypass = NULL;
    }
    else SetLastError( ERROR_SUCCESS );
    return ret;
}

/***********************************************************************
 *          WinHttpGetIEProxyConfigForCurrentUser (winhttp.@)
 */
BOOL WINAPI WinHttpGetIEProxyConfigForCurrentUser( WINHTTP_CURRENT_USER_IE_PROXY_CONFIG *config )
{
    TRACE("%p\n", config);
    return get_ie_proxy_config( config, NULL );
}

static BOOL parse_script_result( const char *result, WINHTTP_PROXY_INFO *info )
{
    const char *p;
    WCHAR *q;
    int len;

    info->dwAccessType    = WINHTTP_ACCESS_TYPE_NO_PROXY;
    info->lpszProxy       = NULL;
    info->lpszProxyBypass = NULL;

    TRACE("%s\n", debugstr_a( result ));

    p = result;
    while (*p)
    {
        const char *start, *end;

        while (*p == ';' || *p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (!*p) break;
        start = p;
        end = start;
        while (*end && *end != ';') end++;
        p = end;
        while (end > start && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r' || end[-1] == '\n')) end--;
        len = end - start;
        if (len == 6 && !_strnicmp( start, "DIRECT", 6 ))
            return TRUE;
        if (len > 5 && !_strnicmp( start, "PROXY", 5 ) && (start[5] == ' ' || start[5] == '\t'))
        {
            const char *addr = start + 5;
            char *tmp;
            while (addr < end && (*addr == ' ' || *addr == '\t')) addr++;
            if (addr >= end) continue;
            if (!(tmp = malloc( (end - addr) + 1 )))
            {
                SetLastError( ERROR_OUTOFMEMORY );
                return FALSE;
            }
            memcpy( tmp, addr, end - addr );
            tmp[end - addr] = 0;
            q = strdupAW( tmp );
            free( tmp );
            if (!q)
            {
                SetLastError( ERROR_OUTOFMEMORY );
                return FALSE;
            }
            len = wcslen( q );
            info->lpszProxy = GlobalAlloc( 0, (len + 1) * sizeof(WCHAR) );
            if (!info->lpszProxy)
            {
                free( q );
                SetLastError( ERROR_OUTOFMEMORY );
                return FALSE;
            }
            memcpy( info->lpszProxy, q, (len + 1) * sizeof(WCHAR) );
            free( q );
            info->dwAccessType = WINHTTP_ACCESS_TYPE_NAMED_PROXY;
            return TRUE;
        }
        /* Skip SOCKS/unknown directives and continue to next entry. */
    }
    return TRUE;
}

static SRWLOCK cache_lock = SRWLOCK_INIT;
static DWORD cached_script_size;
static ULONGLONG cache_update_time;
static char *cached_script;
static WCHAR *cached_url;

static BOOL get_cached_script( const WCHAR *url, char **buffer, DWORD *out_size )
{
    BOOL ret = FALSE;

    *buffer = NULL;
    *out_size = 0;

    AcquireSRWLockExclusive( &cache_lock );
    if (cached_url && !wcscmp( cached_url, url ) && GetTickCount64() - cache_update_time < 60000)
    {
        ret = TRUE;
        if (cached_script)
        {
            if ((*buffer = malloc( cached_script_size )))
            {
                memcpy( *buffer, cached_script, cached_script_size );
                *out_size = cached_script_size;
            }
            else
                SetLastError( ERROR_OUTOFMEMORY );
        }
    }
    ReleaseSRWLockExclusive( &cache_lock );
    return ret;
}

static void cache_script( const WCHAR *url, char *buffer, DWORD size )
{
    AcquireSRWLockExclusive( &cache_lock );
    free( cached_url );
    free( cached_script );
    cached_script_size = 0;
    cached_script = NULL;

    if ((cached_url = wcsdup( url )) && buffer && (cached_script = malloc( size )))
    {
        memcpy( cached_script, buffer, size );
        cached_script_size = size;
    }
    cache_update_time = GetTickCount64();
    ReleaseSRWLockExclusive( &cache_lock );
}

static DWORD pac_remaining_ms( ULONGLONG deadline )
{
    ULONGLONG now = GetTickCount64();
    if (now >= deadline) return 0;
    return (DWORD)min( deadline - now, (ULONGLONG)PAC_DOWNLOAD_DEADLINE_MS );
}

static char *download_script( const WCHAR *url, DWORD *out_size, DWORD timeout_ms )
{
    static const WCHAR *acceptW[] = {L"*/*", NULL};
    HINTERNET ses, con = NULL, req = NULL;
    WCHAR *hostname;
    URL_COMPONENTSW uc;
    DWORD status, size = sizeof(status), offset, to_read, bytes_read, flags = 0, rem;
    ULONGLONG deadline;
    char *tmp, *buffer = NULL;
    BOOL oom = FALSE;

    *out_size = 0;
    SetLastError( ERROR_SUCCESS );
    if (get_cached_script( url, &buffer, out_size ))
    {
        TRACE( "Returning cached result.\n" );
        if (!buffer && GetLastError() != ERROR_OUTOFMEMORY)
            SetLastError( ERROR_WINHTTP_UNABLE_TO_DOWNLOAD_SCRIPT );
        return buffer;
    }

    memset( &uc, 0, sizeof(uc) );
    uc.dwStructSize = sizeof(uc);
    uc.dwHostNameLength = -1;
    uc.dwUrlPathLength = -1;
    if (!WinHttpCrackUrl( url, 0, 0, &uc )) return NULL;
    if (!(hostname = malloc( (uc.dwHostNameLength + 1) * sizeof(WCHAR) )))
    {
        SetLastError( ERROR_OUTOFMEMORY );
        return NULL;
    }
    memcpy( hostname, uc.lpszHostName, uc.dwHostNameLength * sizeof(WCHAR) );
    hostname[uc.dwHostNameLength] = 0;

    /* C6/C7: single deadline across the entire PAC download (including every recv),
     * capped at MAX_PAC_SCRIPT_SIZE (1 MB). */
    deadline = GetTickCount64() + (timeout_ms ? timeout_ms : PAC_DOWNLOAD_DEADLINE_MS);

    if (!(ses = WinHttpOpen( NULL, WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0 ))) goto done;
    if (!(rem = pac_remaining_ms( deadline ))) goto done;
    WinHttpSetTimeouts( ses, rem, rem, rem, rem );
    if (!(con = WinHttpConnect( ses, hostname, uc.nPort, 0 ))) goto done;
    if (uc.nScheme == INTERNET_SCHEME_HTTPS) flags |= WINHTTP_FLAG_SECURE;
    if (!(req = WinHttpOpenRequest( con, NULL, uc.lpszUrlPath, NULL, NULL, acceptW, flags ))) goto done;
    set_request_deadline( req, deadline );
    if (!WinHttpSendRequest( req, NULL, 0, NULL, 0, 0, 0 )) goto done;

    if (!(rem = pac_remaining_ms( deadline ))) goto done;
    WinHttpSetTimeouts( req, rem, rem, rem, rem );
    if (!WinHttpReceiveResponse( req, 0 )) goto done;
    if (!WinHttpQueryHeaders( req, WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER, NULL, &status,
        &size, NULL ) || status != HTTP_STATUS_OK) goto done;

    size = 4096;
    if (!(buffer = malloc( size ))) { oom = TRUE; goto done; }
    to_read = size;
    offset = 0;
    for (;;)
    {
        if (!(rem = pac_remaining_ms( deadline )))
        {
            WARN( "PAC script download exceeded deadline\n" );
            free( buffer );
            buffer = NULL;
            *out_size = 0;
            goto done;
        }
        WinHttpSetTimeouts( req, rem, rem, rem, rem );
        if (offset >= MAX_PAC_SCRIPT_SIZE)
        {
            char extra;
            if (!WinHttpReadData( req, &extra, 1, &bytes_read ))
            {
                free( buffer );
                buffer = NULL;
                *out_size = 0;
                goto done;
            }
            if (bytes_read)
            {
                WARN( "PAC script exceeds %u byte limit\n", MAX_PAC_SCRIPT_SIZE );
                free( buffer );
                buffer = NULL;
                *out_size = 0;
            }
            goto done;
        }
        if (!WinHttpReadData( req, buffer + offset, to_read, &bytes_read ))
        {
            free( buffer );
            buffer = NULL;
            *out_size = 0;
            goto done;
        }
        if (!bytes_read) break;
        to_read -= bytes_read;
        offset += bytes_read;
        *out_size += bytes_read;
        if (!to_read && offset < MAX_PAC_SCRIPT_SIZE)
        {
            DWORD new_size = (size > MAX_PAC_SCRIPT_SIZE / 2) ? MAX_PAC_SCRIPT_SIZE : size * 2;
            if (!(tmp = realloc( buffer, new_size )))
            {
                free( buffer );
                buffer = NULL;
                *out_size = 0;
                oom = TRUE;
                goto done;
            }
            buffer = tmp;
            to_read = new_size - offset;
            size = new_size;
        }
    }

done:
    WinHttpCloseHandle( req );
    WinHttpCloseHandle( con );
    WinHttpCloseHandle( ses );
    free( hostname );
    if (oom)
        SetLastError( ERROR_OUTOFMEMORY );
    else
    {
        cache_script( url, buffer, *out_size );
        if (!buffer) SetLastError( ERROR_WINHTTP_UNABLE_TO_DOWNLOAD_SCRIPT );
    }
    return buffer;
}

struct AUTO_PROXY_SCRIPT_BUFFER
{
    DWORD dwStructSize;
    LPSTR lpszScriptBuffer;
    DWORD dwScriptBufferSize;
};

BOOL WINAPI InternetDeInitializeAutoProxyDll(LPSTR, DWORD);
BOOL WINAPI InternetGetProxyInfo(LPCSTR, DWORD, LPSTR, DWORD, LPSTR *, LPDWORD);
BOOL WINAPI InternetInitializeAutoProxyDll(DWORD, LPSTR, LPSTR, void *, struct AUTO_PROXY_SCRIPT_BUFFER *);

static SRWLOCK jsproxy_lock = SRWLOCK_INIT;

#define MAX_SCHEME_LENGTH 32
static BOOL run_script( char *script, DWORD size, const WCHAR *url, WINHTTP_PROXY_INFO *info,
                        DWORD flags, WCHAR **raw_resultW )
{
    WCHAR scheme[MAX_SCHEME_LENGTH + 1], buf[MAX_HOST_NAME_LENGTH + 1], *hostname;
    BOOL ret = FALSE;
    char *result = NULL, *urlA, *hostnameA;
    DWORD len, len_scheme, len_hostname;
    struct AUTO_PROXY_SCRIPT_BUFFER buffer;
    URL_COMPONENTSW uc;

    if (raw_resultW) *raw_resultW = NULL;

    memset( &uc, 0, sizeof(uc) );
    uc.dwStructSize = sizeof(uc);
    uc.dwSchemeLength = -1;
    uc.dwHostNameLength = -1;

    if (!WinHttpCrackUrl( url, 0, 0, &uc )) return FALSE;

    if (uc.dwSchemeLength > MAX_SCHEME_LENGTH) return FALSE;
    memcpy( scheme, uc.lpszScheme, uc.dwSchemeLength * sizeof(WCHAR) );
    scheme[uc.dwSchemeLength] = 0;
    wcslwr( scheme );
    len_scheme = WideCharToMultiByte( CP_ACP, 0, scheme, uc.dwSchemeLength, NULL, 0, NULL, NULL );

    if (flags & WINHTTP_AUTOPROXY_HOST_LOWERCASE && !(flags & WINHTTP_AUTOPROXY_HOST_KEEPCASE))
    {
        if (uc.dwHostNameLength > MAX_HOST_NAME_LENGTH) return FALSE;
        memcpy( buf, uc.lpszHostName, uc.dwHostNameLength * sizeof(WCHAR) );
        buf[uc.dwHostNameLength] = 0;
        wcslwr( buf );
        hostname = buf;
    }
    else
    {
        hostname = uc.lpszHostName;
    }
    len_hostname = WideCharToMultiByte( CP_ACP, 0, hostname, uc.dwHostNameLength, NULL, 0, NULL, NULL );

    len = WideCharToMultiByte( CP_ACP, 0, uc.lpszHostName + uc.dwHostNameLength, -1, NULL, 0, NULL, NULL );
    if (!(urlA = malloc( len + len_scheme + len_hostname + 3 )))
    {
        SetLastError( ERROR_OUTOFMEMORY );
        return FALSE;
    }
    WideCharToMultiByte( CP_ACP, 0, scheme, uc.dwSchemeLength, urlA, len_scheme, NULL, NULL );
    urlA[len_scheme++] = ':';
    urlA[len_scheme++] = '/';
    urlA[len_scheme++] = '/';
    WideCharToMultiByte( CP_ACP, 0, hostname, uc.dwHostNameLength, urlA + len_scheme, len_hostname, NULL, NULL );
    hostnameA = urlA + len_scheme;
    WideCharToMultiByte( CP_ACP, 0, uc.lpszHostName + uc.dwHostNameLength, -1, urlA + len_scheme + len_hostname,
                         len, NULL, NULL );

    buffer.dwStructSize = sizeof(buffer);
    buffer.lpszScriptBuffer = script;
    buffer.dwScriptBufferSize = size;

    /* jsproxy stores one global script across init/get/deinit; hold jsproxy_lock
     * only around script execution, never around download_script().
     * Known gap (S7): an endless/slow PAC script blocks jsproxy_lock for all threads. */
    AcquireSRWLockExclusive( &jsproxy_lock );
    if (InternetInitializeAutoProxyDll( 0, NULL, NULL, NULL, &buffer ))
    {
        ret = InternetGetProxyInfo( urlA, strlen(urlA), hostnameA, len_hostname, &result, &len );
        InternetDeInitializeAutoProxyDll( NULL, 0 );
    }
    ReleaseSRWLockExclusive( &jsproxy_lock );

    free( urlA );
    if (ret && result)
    {
        if (raw_resultW && !(*raw_resultW = strdupAW( result )))
        {
            free( result );
            SetLastError( ERROR_OUTOFMEMORY );
            return FALSE;
        }
        SetLastError( ERROR_SUCCESS );
        ret = parse_script_result( result, info );
        free( result );
        if (!ret && raw_resultW)
        {
            free( *raw_resultW );
            *raw_resultW = NULL;
        }
    }
    else ret = FALSE;
    return ret;
}

static BOOL get_proxy_for_url( struct session *session, const WCHAR *url,
                               WINHTTP_AUTOPROXY_OPTIONS *options, WINHTTP_PROXY_INFO *info,
                               DWORD timeout_ms, WCHAR **raw_resultW, BOOL *script_error )
{
    WCHAR *pac_url;
    char *script = NULL;
    DWORD size = 0;
    BOOL ret = FALSE;

    if (raw_resultW) *raw_resultW = NULL;
    if (script_error) *script_error = FALSE;
    if (!url || !options || !info ||
        !(options->dwFlags & (WINHTTP_AUTOPROXY_AUTO_DETECT|WINHTTP_AUTOPROXY_CONFIG_URL)) ||
        ((options->dwFlags & WINHTTP_AUTOPROXY_AUTO_DETECT) && !options->dwAutoDetectFlags) ||
        (options->dwFlags & WINHTTP_AUTOPROXY_CONFIG_URL && !options->lpszAutoConfigUrl))
    {
        SetLastError( ERROR_INVALID_PARAMETER );
        return FALSE;
    }

    if (options->dwFlags & WINHTTP_AUTOPROXY_AUTO_DETECT &&
        WinHttpDetectAutoProxyConfigUrl( options->dwAutoDetectFlags, &pac_url ))
    {
        script = download_script( pac_url, &size, timeout_ms );
        GlobalFree( pac_url );
        if (!script && GetLastError() == ERROR_OUTOFMEMORY) return FALSE;
    }

    if (!script && options->dwFlags & WINHTTP_AUTOPROXY_CONFIG_URL)
    {
        script = download_script( options->lpszAutoConfigUrl, &size, timeout_ms );
        if (!script && GetLastError() == ERROR_OUTOFMEMORY) return FALSE;
    }

    if (script)
    {
        SetLastError( ERROR_SUCCESS );
        ret = run_script( script, size, url, info, options->dwFlags, raw_resultW );
        free( script );
        if (!ret && GetLastError() != ERROR_OUTOFMEMORY && script_error)
            *script_error = TRUE;
    }
    else if (options->dwFlags & WINHTTP_AUTOPROXY_ALLOW_STATIC)
    {
        ret = WinHttpGetDefaultProxyConfiguration( info );
    }

    if (ret) SetLastError( ERROR_SUCCESS );
    return ret;
}

/***********************************************************************
 *          WinHttpGetProxyForUrl (winhttp.@)
 */
BOOL WINAPI WinHttpGetProxyForUrl( HINTERNET hsession, LPCWSTR url, WINHTTP_AUTOPROXY_OPTIONS *options,
                                   WINHTTP_PROXY_INFO *info )
{
    struct session *session;
    BOOL ret;

    TRACE("%p, %s, %p, %p\n", hsession, debugstr_w(url), options, info);

    if (!(session = (struct session *)grab_object( hsession )))
    {
        SetLastError( ERROR_INVALID_HANDLE );
        return FALSE;
    }
    if (session->hdr.type != WINHTTP_HANDLE_TYPE_SESSION)
    {
        release_object( &session->hdr );
        SetLastError( ERROR_WINHTTP_INCORRECT_HANDLE_TYPE );
        return FALSE;
    }

    ret = get_proxy_for_url( session, url, options, info, 0, NULL, NULL );

    release_object( &session->hdr );
    return ret;
}

/***********************************************************************
 *          WinHttpSetDefaultProxyConfiguration (winhttp.@)
 */
BOOL WINAPI WinHttpSetDefaultProxyConfiguration( WINHTTP_PROXY_INFO *info )
{
    LONG l;
    HKEY key;
    BOOL ret = FALSE;
    const WCHAR *src;

    TRACE("%p\n", info);

    if (!info)
    {
        SetLastError( ERROR_INVALID_PARAMETER );
        return FALSE;
    }
    switch (info->dwAccessType)
    {
    case WINHTTP_ACCESS_TYPE_NO_PROXY:
        break;
    case WINHTTP_ACCESS_TYPE_NAMED_PROXY:
        if (!info->lpszProxy)
        {
            SetLastError( ERROR_INVALID_PARAMETER );
            return FALSE;
        }
        /* Only ASCII characters are allowed */
        for (src = info->lpszProxy; *src; src++)
            if (*src > 0x7f)
            {
                SetLastError( ERROR_INVALID_PARAMETER );
                return FALSE;
            }
        if (info->lpszProxyBypass)
        {
            for (src = info->lpszProxyBypass; *src; src++)
                if (*src > 0x7f)
                {
                    SetLastError( ERROR_INVALID_PARAMETER );
                    return FALSE;
                }
        }
        break;
    default:
        SetLastError( ERROR_INVALID_PARAMETER );
        return FALSE;
    }

    l = RegCreateKeyExW( HKEY_LOCAL_MACHINE, path_connections, 0, NULL, 0,
        KEY_WRITE, NULL, &key, NULL );
    if (!l)
    {
        DWORD size = sizeof(struct connection_settings_header) + 2 * sizeof(DWORD);
        BYTE *buf;

        if (info->dwAccessType == WINHTTP_ACCESS_TYPE_NAMED_PROXY)
        {
            size += lstrlenW( info->lpszProxy );
            if (info->lpszProxyBypass)
                size += lstrlenW( info->lpszProxyBypass );
        }
        if ((buf = malloc( size )))
        {
            struct connection_settings_header *hdr =
                (struct connection_settings_header *)buf;
            DWORD *len = (DWORD *)(hdr + 1);

            hdr->magic = WINHTTP_SETTINGS_MAGIC;
            hdr->unknown = 0;
            if (info->dwAccessType == WINHTTP_ACCESS_TYPE_NAMED_PROXY)
            {
                BYTE *dst;

                hdr->flags = PROXY_TYPE_PROXY;
                *len++ = lstrlenW( info->lpszProxy );
                for (dst = (BYTE *)len, src = info->lpszProxy; *src;
                    src++, dst++)
                    *dst = *src;
                len = (DWORD *)dst;
                if (info->lpszProxyBypass)
                {
                    *len++ = lstrlenW( info->lpszProxyBypass );
                    for (dst = (BYTE *)len, src = info->lpszProxyBypass; *src;
                        src++, dst++)
                        *dst = *src;
                }
                else
                    *len++ = 0;
            }
            else
            {
                hdr->flags = PROXY_TYPE_DIRECT;
                *len++ = 0;
                *len++ = 0;
            }
            l = RegSetValueExW( key, L"WinHttpSettings", 0, REG_BINARY, buf, size );
            if (!l)
                ret = TRUE;
            free( buf );
        }
        RegCloseKey( key );
    }
    if (ret) SetLastError( ERROR_SUCCESS );
    return ret;
}

/***********************************************************************
 *          WinHttpCreateProxyResolver (winhttp.@)
 */
DWORD WINAPI WinHttpCreateProxyResolver( HINTERNET hsession, HINTERNET *hresolver )
{
    FIXME("%p, %p\n", hsession, hresolver);
    return ERROR_WINHTTP_AUTO_PROXY_SERVICE_ERROR;
}

/***********************************************************************
 *          WinHttpFreeProxyResult (winhttp.@)
 */
void WINAPI WinHttpFreeProxyResult( WINHTTP_PROXY_RESULT *result )
{
    FIXME("%p\n", result);
}

/***********************************************************************
 *          WinHttpFreeProxyResultEx (winhttp.@)
 */
void WINAPI WinHttpFreeProxyResultEx( WINHTTP_PROXY_RESULT_EX *result )
{
    FIXME("%p\n", result);
}

/***********************************************************************
 *          WinHttpFreeProxySettings (winhttp.@)
 */
void WINAPI WinHttpFreeProxySettings( WINHTTP_PROXY_SETTINGS *settings )
{
    FIXME("%p\n", settings);
}

/***********************************************************************
 *          WinHttpGetProxyForUrlEx (winhttp.@)
 */
DWORD WINAPI WinHttpGetProxyForUrlEx( HINTERNET hresolver, const WCHAR *url, WINHTTP_AUTOPROXY_OPTIONS *options,
                                      DWORD_PTR ctx )
{
    FIXME( "%p, %s, %p, %Ix\n", hresolver, debugstr_w(url), options, ctx );
    return ERROR_WINHTTP_AUTO_PROXY_SERVICE_ERROR;
}

/***********************************************************************
 *          WinHttpGetProxyForUrlEx2 (winhttp.@)
 */
DWORD WINAPI WinHttpGetProxyForUrlEx2( HINTERNET hresolver, const WCHAR *url, WINHTTP_AUTOPROXY_OPTIONS *options,
                                       DWORD selection_len, BYTE *selection, DWORD_PTR ctx )
{
    FIXME( "%p, %s, %p, %lu, %p, %Ix\n", hresolver, debugstr_w(url), options, selection_len, selection, ctx );
    return ERROR_WINHTTP_AUTO_PROXY_SERVICE_ERROR;
}

/***********************************************************************
 *          WinHttpGetProxyResult (winhttp.@)
 */
DWORD WINAPI WinHttpGetProxyResult( HINTERNET hresolver, WINHTTP_PROXY_RESULT *result )
{
    FIXME("%p, %p\n", hresolver, result);
    return ERROR_WINHTTP_AUTO_PROXY_SERVICE_ERROR;
}

/***********************************************************************
 *          WinHttpGetProxyResultEx (winhttp.@)
 */
DWORD WINAPI WinHttpGetProxyResultEx( HINTERNET hresolver, WINHTTP_PROXY_RESULT_EX *result )
{
    FIXME("%p, %p\n", hresolver, result);
    return ERROR_WINHTTP_AUTO_PROXY_SERVICE_ERROR;
}

/***********************************************************************
 *          WinHttpGetProxySettingsVersion (winhttp.@)
 */
DWORD WINAPI WinHttpGetProxySettingsVersion( HINTERNET hsession, DWORD *version )
{
    FIXME("%p, %p\n", hsession, version);
    return ERROR_WINHTTP_AUTO_PROXY_SERVICE_ERROR;
}

/***********************************************************************
 *          WinHttpReadProxySettings (winhttp.@)
 */
DWORD WINAPI WinHttpReadProxySettings( HINTERNET hsession, const WCHAR *connection, BOOL use_defaults,
                                       BOOL set_autodiscover, DWORD *version, BOOL *defaults_returned,
                                       WINHTTP_PROXY_SETTINGS *settings)
{
    FIXME("%p, %s, %d, %d, %p, %p, %p\n", hsession, debugstr_w(connection), use_defaults, set_autodiscover,
          version, defaults_returned, settings);
    return ERROR_WINHTTP_AUTO_PROXY_SERVICE_ERROR;
}

/***********************************************************************
 *          WinHttpResetAutoProxy (winhttp.@)
 */
DWORD WINAPI WinHttpResetAutoProxy( HINTERNET hsession, DWORD flags )
{
    FIXME( "%p, %#lx\n", hsession, flags );
    return ERROR_WINHTTP_AUTO_PROXY_SERVICE_ERROR;
}

DWORD WINAPI WinHttpWriteProxySettings( HINTERNET hsession, BOOL force, WINHTTP_PROXY_SETTINGS *settings )
{
    FIXME("%p, %d, %p\n", hsession, force, settings);
    return ERROR_WINHTTP_AUTO_PROXY_SERVICE_ERROR;
}

/***********************************************************************
 *          WinHttpSetStatusCallback (winhttp.@)
 */
WINHTTP_STATUS_CALLBACK WINAPI WinHttpSetStatusCallback( HINTERNET handle, WINHTTP_STATUS_CALLBACK callback,
                                                         DWORD flags, DWORD_PTR reserved )
{
    struct object_header *hdr;
    WINHTTP_STATUS_CALLBACK ret;

    TRACE( "%p, %p, %#lx, %Ix\n", handle, callback, flags, reserved );

    if (!(hdr = grab_object( handle )))
    {
        SetLastError( ERROR_INVALID_HANDLE );
        return WINHTTP_INVALID_STATUS_CALLBACK;
    }
    ret = hdr->callback;
    hdr->callback = callback;
    hdr->notify_mask = flags;

    release_object( hdr );
    SetLastError( ERROR_SUCCESS );
    return ret;
}

/***********************************************************************
 *          WinHttpSetTimeouts (winhttp.@)
 */
BOOL WINAPI WinHttpSetTimeouts( HINTERNET handle, int resolve, int connect, int send, int receive )
{
    BOOL ret = TRUE;
    struct object_header *hdr;

    TRACE("%p, %d, %d, %d, %d\n", handle, resolve, connect, send, receive);

    if (resolve < -1 || connect < -1 || send < -1 || receive < -1)
    {
        SetLastError( ERROR_INVALID_PARAMETER );
        return FALSE;
    }

    if (!(hdr = grab_object( handle )))
    {
        SetLastError( ERROR_INVALID_HANDLE );
        return FALSE;
    }

    switch(hdr->type)
    {
    case WINHTTP_HANDLE_TYPE_REQUEST:
    {
        struct request *request = (struct request *)hdr;
        request->connect_timeout = connect;

        if (resolve < 0) resolve = 0;
        request->resolve_timeout = resolve;

        if (send < 0) send = 0;
        request->send_timeout = send;

        if (receive < 0) receive = 0;
        request->receive_timeout = receive;

        if (request->netconn)
        {
            if (netconn_set_timeout( request->netconn, TRUE, send )) ret = FALSE;
            if (netconn_set_timeout( request->netconn, FALSE, receive )) ret = FALSE;
        }
        break;
    }
    case WINHTTP_HANDLE_TYPE_SESSION:
    {
        struct session *session = (struct session *)hdr;
        session->connect_timeout = connect;

        if (resolve < 0) resolve = 0;
        session->resolve_timeout = resolve;

        if (send < 0) send = 0;
        session->send_timeout = send;

        if (receive < 0) receive = 0;
        session->receive_timeout = receive;
        break;
    }
    default:
        SetLastError( ERROR_WINHTTP_INCORRECT_HANDLE_TYPE );
        ret = FALSE;
    }
    release_object( hdr );
    if (ret) SetLastError( ERROR_SUCCESS );
    return ret;
}

static const WCHAR wkday[7][4] =
    {L"Sun", L"Mon", L"Tue", L"Wed", L"Thu", L"Fri", L"Sat"};
static const WCHAR month[12][4] =
    {L"Jan", L"Feb", L"Mar", L"Apr", L"May", L"Jun", L"Jul", L"Aug", L"Sep", L"Oct", L"Nov", L"Dec"};

/***********************************************************************
 *           WinHttpTimeFromSystemTime (WININET.@)
 */
BOOL WINAPI WinHttpTimeFromSystemTime( const SYSTEMTIME *time, LPWSTR string )
{
    TRACE("%p, %p\n", time, string);

    if (!time || !string || time->wDayOfWeek > 6 || time->wMonth < 1 || time->wMonth > 12)
    {
        SetLastError( ERROR_INVALID_PARAMETER );
        return FALSE;
    }

    swprintf( string, WINHTTP_TIME_FORMAT_BUFSIZE / sizeof(WCHAR),
              L"%s, %02d %s %4d %02d:%02d:%02d GMT",
              wkday[time->wDayOfWeek],
              time->wDay,
              month[time->wMonth - 1],
              time->wYear,
              time->wHour,
              time->wMinute,
              time->wSecond );

    SetLastError( ERROR_SUCCESS );
    return TRUE;
}

/***********************************************************************
 *           WinHttpTimeToSystemTime (WININET.@)
 */
BOOL WINAPI WinHttpTimeToSystemTime( LPCWSTR string, SYSTEMTIME *time )
{
    unsigned int i;
    const WCHAR *s = string;
    WCHAR *end;

    TRACE("%s, %p\n", debugstr_w(string), time);

    if (!string || !time)
    {
        SetLastError( ERROR_INVALID_PARAMETER );
        return FALSE;
    }

    /* Windows does this too */
    GetSystemTime( time );

    /*  Convert an RFC1123 time such as 'Fri, 07 Jan 2005 12:06:35 GMT' into
     *  a SYSTEMTIME structure.
     */

    SetLastError( ERROR_SUCCESS );

    while (*s && !iswalpha( *s )) s++;
    if (s[0] == '\0' || s[1] == '\0' || s[2] == '\0') return TRUE;
    time->wDayOfWeek = 7;

    for (i = 0; i < 7; i++)
    {
        if (towupper( wkday[i][0] ) == towupper( s[0] ) &&
            towupper( wkday[i][1] ) == towupper( s[1] ) &&
            towupper( wkday[i][2] ) == towupper( s[2] ) )
        {
            time->wDayOfWeek = i;
            break;
        }
    }

    if (time->wDayOfWeek > 6) return TRUE;
    while (*s && !iswdigit( *s )) s++;
    time->wDay = wcstol( s, &end, 10 );
    s = end;

    while (*s && !iswalpha( *s )) s++;
    if (s[0] == '\0' || s[1] == '\0' || s[2] == '\0') return TRUE;
    time->wMonth = 0;

    for (i = 0; i < 12; i++)
    {
        if (towupper( month[i][0]) == towupper( s[0] ) &&
            towupper( month[i][1]) == towupper( s[1] ) &&
            towupper( month[i][2]) == towupper( s[2] ) )
        {
            time->wMonth = i + 1;
            break;
        }
    }
    if (time->wMonth == 0) return TRUE;

    while (*s && !iswdigit( *s )) s++;
    if (*s == '\0') return TRUE;
    time->wYear = wcstol( s, &end, 10 );
    s = end;

    while (*s && !iswdigit( *s )) s++;
    if (*s == '\0') return TRUE;
    time->wHour = wcstol( s, &end, 10 );
    s = end;

    while (*s && !iswdigit( *s )) s++;
    if (*s == '\0') return TRUE;
    time->wMinute = wcstol( s, &end, 10 );
    s = end;

    while (*s && !iswdigit( *s )) s++;
    if (*s == '\0') return TRUE;
    time->wSecond = wcstol( s, &end, 10 );

    time->wMilliseconds = 0;
    return TRUE;
}
