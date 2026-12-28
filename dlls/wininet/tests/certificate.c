/*
 * Tests for the connections that WinINet keeps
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

#define SECURITY_WIN32
#include <stdarg.h>
#include <windef.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <schannel.h>
#include <wininet.h>
#include <wincrypt.h>
#include <sspi.h>

#include "wine/test.h"

#define IGNORE_CA      SECURITY_FLAG_IGNORE_UNKNOWN_CA
#define IGNORE_NAME    SECURITY_FLAG_IGNORE_CERT_CN_INVALID
#define IGNORE_ALL     (SECURITY_SET_MASK)

static WCHAR container[64];

static const CERT_CONTEXT *create_certificate(void)
{
    WCHAR provider[] = MS_ENH_RSA_AES_PROV_W;
    CRYPT_KEY_PROV_INFO key = { container, provider, PROV_RSA_AES, 0, 0, NULL, AT_KEYEXCHANGE };
    CRYPT_ALGORITHM_IDENTIFIER algorithm = { (char *)szOID_RSA_SHA256RSA };
    BYTE subject[64];
    CERT_NAME_BLOB blob = { sizeof(subject), subject };
    const CERT_CONTEXT *cert;
    BOOL ret;

    ret = CertStrToNameW( X509_ASN_ENCODING, L"CN=winetest", CERT_X500_NAME_STR, NULL, subject, &blob.cbData, NULL );
    ok( ret, "got %#lx\n", GetLastError() );
    cert = CertCreateSelfSignCertificate( 0, &blob, 0, &key, &algorithm, NULL, NULL, NULL );
    ok( cert != NULL, "got %#lx\n", GetLastError() );
    return cert;
}

static BOOL server_handshake( CredHandle *cred, SOCKET c, CtxtHandle *ctx )
{
    SecBuffer in[2], out;
    SecBufferDesc in_desc = { SECBUFFER_VERSION, 2, in }, out_desc = { SECBUFFER_VERSION, 1, &out };
    SECURITY_STATUS status = SEC_I_CONTINUE_NEEDED;
    BOOL have_ctx = FALSE;
    DWORD len = 0, attrs;
    BYTE buf[16384];
    int ret;

    while (status == SEC_I_CONTINUE_NEEDED || status == SEC_E_INCOMPLETE_MESSAGE)
    {
        if (!len || status == SEC_E_INCOMPLETE_MESSAGE)
        {
            if ((ret = recv( c, (char *)buf + len, sizeof(buf) - len, 0 )) <= 0) break;
            len += ret;
        }
        in[0].BufferType = SECBUFFER_TOKEN;
        in[0].pvBuffer = buf;
        in[0].cbBuffer = len;
        in[1].BufferType = SECBUFFER_EMPTY;
        in[1].pvBuffer = NULL;
        in[1].cbBuffer = 0;
        out.BufferType = SECBUFFER_TOKEN;
        out.pvBuffer = NULL;
        out.cbBuffer = 0;
        status = AcceptSecurityContext( cred, have_ctx ? ctx : NULL, &in_desc,
                                        ASC_REQ_ALLOCATE_MEMORY | ASC_REQ_STREAM | ASC_REQ_CONFIDENTIALITY,
                                        0, ctx, &out_desc, &attrs, NULL );
        if (status == SEC_E_INCOMPLETE_MESSAGE) continue;
        if (status == SEC_E_OK || status == SEC_I_CONTINUE_NEEDED) have_ctx = TRUE;
        if (out.cbBuffer && out.pvBuffer)
        {
            send( c, out.pvBuffer, out.cbBuffer, 0 );
            FreeContextBuffer( out.pvBuffer );
        }
        if (in[1].BufferType == SECBUFFER_EXTRA)
        {
            memmove( buf, buf + len - in[1].cbBuffer, in[1].cbBuffer );
            len = in[1].cbBuffer;
        }
        else len = 0;
    }
    /* the client may have gone, because of the certificate */
    if (status != SEC_E_OK && have_ctx) DeleteSecurityContext( ctx );
    return status == SEC_E_OK;
}

struct server
{
    SOCKET s;
    WORD port;
    CredHandle *cred; /* NULL for plain HTTP */
    BOOL both;        /* plain HTTP too, as the client begins */
    LPTHREAD_START_ROUTINE proc; /* for each connection */
    LONG connections;
    LONG requests;
};

struct connection
{
    struct server *server;
    SOCKET s;
    LONG number;
};

/* the response goes into the same buffer, which has room for the header and the trailer */
static void send_response( SOCKET s, CtxtHandle *ctx, const SecPkgContext_StreamSizes *sizes, const char *response )
{
    char buf[4096];
    SecBuffer bufs[4] = {{ sizes->cbHeader, SECBUFFER_STREAM_HEADER, buf },
                         { strlen( response ), SECBUFFER_DATA, buf + sizes->cbHeader },
                         { sizes->cbTrailer, SECBUFFER_STREAM_TRAILER, buf + sizes->cbHeader + strlen( response ) }};
    SecBufferDesc desc = { SECBUFFER_VERSION, 4, bufs };
    SECURITY_STATUS status;

    memcpy( bufs[1].pvBuffer, response, bufs[1].cbBuffer );
    if (ctx)
    {
        status = EncryptMessage( ctx, 0, &desc, 0 );
        ok( status == SEC_E_OK, "got %#lx\n", status );
    }
    send( s, buf, bufs[0].cbBuffer + bufs[1].cbBuffer + bufs[2].cbBuffer, 0 );
}

/* returns 0 at the end; a request is one record */
static BOOL receive_request( SOCKET s, CtxtHandle *ctx, char *buf, DWORD size )
{
    SecBuffer bufs[4];
    SecBufferDesc desc = { SECBUFFER_VERSION, 4, bufs };
    DWORD len = 0, end = ctx ? 5 : size - 1;
    int ret;

    /* one record and nothing of the next */
    while (len < end && end < size && (ret = recv( s, buf + len, end - len, 0 )) > 0)
    {
        SECURITY_STATUS status;

        len += ret;
        if (!ctx)
        {
            buf[len] = 0;
            if (strstr( buf, "\r\n\r\n" )) return TRUE;
            continue;
        }
        if (len == 5) end = 5 + MAKEWORD( buf[4], buf[3] );
        if (len < end) continue;
        memset( bufs, 0, sizeof(bufs) );
        bufs[0].BufferType = SECBUFFER_DATA;
        bufs[0].pvBuffer = buf;
        bufs[0].cbBuffer = len;
        status = DecryptMessage( ctx, &desc, 0, NULL );
        if (status == SEC_E_INCOMPLETE_MESSAGE) continue;
        if (status != SEC_E_OK || bufs[1].BufferType != SECBUFFER_DATA) return FALSE;
        memmove( buf, bufs[1].pvBuffer, bufs[1].cbBuffer );
        buf[bufs[1].cbBuffer] = 0;
        return TRUE;
    }
    return FALSE;
}

/* The answer is the number of the connection and its user, or "-". The path "/login" wants an NTLM login, with any password.
 * The answers to its steps have no content. "/basic" wants a Basic login, with any name and password, and the answer has both.
 * Both can be followed by "/to=port/path", which is a redirect to that path. "/proxy" is refused as a proxy does it. */
static char cookie_log[256];

static DWORD CALLBACK connection_proc( void *arg )
{
    /* any names, and 0123456789abcdef as the challenge */
    static const char challenge[] = "TlRMTVNTUAACAAAABgAGADgAAAAVgoriASNFZ4mrze8AAAAAAAAAAE4ATgA+AAAACgBhSgAAAA9XAEUAWAACAAYAVwBFAFgAAQAM"
        "AFcARQBYAFMAUgBWAAQAEAB3AGUAeAAuAHQAZQBzAHQAAwAYAHMAcgB2AC4AdwBlAHgALgB0AGUAcwB0AAAAAAA=";
    struct connection conn = *(struct connection *)arg;
    char buf[4096], response[512], user[32] = "-", basic[32], body[80], set_cookie[80], *auth, *to, *cookie;
    SecPkgContext_StreamSizes sizes = { 0 };
    SECURITY_STATUS status;
    CtxtHandle ctx, *tls = NULL;
    BYTE token[1536];
    DWORD size;

    free( arg );
    if (conn.server->both && recv( conn.s, buf, 1, MSG_PEEK ) != 1)
    {
        closesocket( conn.s );
        return 0;
    }
    if (conn.server->cred && (!conn.server->both || buf[0] == 0x16))
    {
        if (!server_handshake( conn.server->cred, conn.s, &ctx ))
        {
            closesocket( conn.s );
            return 0;
        }
        tls = &ctx;
        status = QueryContextAttributesW( &ctx, SECPKG_ATTR_STREAM_SIZES, &sizes );
        ok( status == SEC_E_OK, "got %#lx\n", status );
    }
    while (receive_request( conn.s, tls, buf, sizeof(buf) ))
    {
        InterlockedIncrement( &conn.server->requests );
        cookie = strstr( buf, "\r\nCookie: " );
        if (strlen( cookie_log ) < sizeof(cookie_log) - 64)
            sprintf( cookie_log + strlen( cookie_log ), "[%.*s]", cookie ? min( (int)strcspn( cookie + 10, "\r" ), 60 ) : 0, cookie ? cookie + 10 : "" );
        /* "/set=a=1" sets this one, "/del=a" deletes it */
        set_cookie[0] = 0;
        if ((cookie = strstr( buf, "/set=" ))) sprintf( set_cookie, "Set-Cookie: %.3s; path=/\r\n", cookie + 5 );
        if ((cookie = strstr( buf, "/del=" )))
            sprintf( set_cookie, "Set-Cookie: %c=x; path=/; expires=Mon, 01-Jan-2001 00:00:00 GMT\r\n", cookie[5] );
        basic[0] = 0;
        size = sizeof(basic) - 1;
        if ((auth = strstr( buf, "\r\nAuthorization: Basic " )))
        {
            auth += strlen( "\r\nAuthorization: Basic " );
            if (!CryptStringToBinaryA( auth, strcspn( auth, "\r" ), CRYPT_STRING_BASE64, (BYTE *)basic, &size, NULL, NULL )) size = 0;
            basic[size] = 0;
        }
        size = sizeof(token);
        token[8] = 0;
        if ((auth = strstr( buf, "\r\nAuthorization: NTLM " )))
        {
            auth += strlen( "\r\nAuthorization: NTLM " );
            *strstr( auth, "\r\n" ) = 0;
            if (!CryptStringToBinaryA( auth, 0, CRYPT_STRING_BASE64, token, &size, NULL, NULL ) || size < 12) token[8] = 0;
        }
        if (token[8] == 1)
        {
            strcpy( user, "-" );
            sprintf( response, "HTTP/1.1 401 Go on\r\nWWW-Authenticate: NTLM %s\r\nContent-Length: 0\r\n\r\n", challenge );
            send_response( conn.s, tls, &sizes, response );
            continue;
        }
        if (token[8] == 3 && size > 44)
        {
            DWORD len = *(WORD *)(token + 36), offset = *(DWORD *)(token + 40);

            if (offset <= size && len <= size - offset)
                user[WideCharToMultiByte( CP_ACP, 0, (WCHAR *)(token + offset), len / sizeof(WCHAR), user, sizeof(user) - 1, NULL, NULL )] = 0;
        }
        else if (!strcmp( user, "-" ) && !strncmp( buf, "GET /login", 10 ))
        {
            send_response( conn.s, tls, &sizes, "HTTP/1.1 401 Who\r\nWWW-Authenticate: NTLM\r\nContent-Length: 0\r\n\r\n" );
            continue;
        }
        if (!basic[0] && !strncmp( buf, "GET /basic", 10 ))
        {
            sprintf( response, "HTTP/1.1 401 Who\r\n%sWWW-Authenticate: Basic realm=\"winetest\"\r\nContent-Length: 0\r\n\r\n", set_cookie );
            send_response( conn.s, tls, &sizes, response );
            continue;
        }
        if (!strncmp( buf, "GET /proxy", 10 ) && !strstr( buf, "\r\nProxy-Authorization: " ))
        {
            send_response( conn.s, tls, &sizes, "HTTP/1.1 407 Who\r\nProxy-Authenticate: Basic realm=\"winetest\"\r\nContent-Length: 0\r\n\r\n" );
            continue;
        }
        if ((to = strstr( buf, "/to=" )) && to < strstr( buf, "\r\n" ))
        {
            *strchr( to, ' ' ) = 0;
            sprintf( response, "HTTP/1.1 302 Go\r\n%sLocation: http%s://%s127.0.0.%s:%s\r\nContent-Length: 0\r\n\r\n", set_cookie,
                     strstr( buf, "/tls/" ) ? "s" : "", strstr( buf, "/named/" ) ? "bob:any@" : "", strstr( buf, "/second/" ) ? "2" : "1", to + 4 );
            send_response( conn.s, tls, &sizes, response );
            continue;
        }
        sprintf( body, "%ld %s", conn.number, basic[0] ? basic : user );
        if (conn.server->both) strcat( body, tls ? " tls" : " plain" );
        sprintf( response, "HTTP/1.1 200 OK\r\n%s%sContent-Length: %u\r\n\r\n%s", set_cookie,
                 strstr( buf, "/close" ) ? "Connection: close\r\n" : "", (int)strlen( body ), body );
        send_response( conn.s, tls, &sizes, response );
        if (strstr( buf, "/close" )) break;
    }
    if (tls) DeleteSecurityContext( tls );
    closesocket( conn.s );
    return 0;
}

static DWORD CALLBACK server_proc( void *arg )
{
    struct server *server = arg;
    DWORD timeout = 10000;
    SOCKET s;

    while ((s = accept( server->s, NULL, NULL )) != INVALID_SOCKET)
    {
        struct connection *conn = malloc( sizeof(*conn) );

        setsockopt( s, SOL_SOCKET, SO_RCVTIMEO, (char *)&timeout, sizeof(timeout) );
        conn->server = server;
        conn->s = s;
        conn->number = ++server->connections;
        CloseHandle( CreateThread( NULL, 0, server->proc, conn, 0, NULL ));
    }
    return 0;
}

static HANDLE start_server_at( ULONG address, struct server *server, CredHandle *cred )
{
    struct sockaddr_in addr = { AF_INET };
    int len = sizeof(addr);

    server->cred = cred;
    server->both = FALSE;
    server->proc = connection_proc;
    server->connections = 0;
    server->requests = 0;
    server->s = socket( AF_INET, SOCK_STREAM, 0 );
    addr.sin_addr.s_addr = htonl( address );
    ok( !bind( server->s, (struct sockaddr *)&addr, sizeof(addr) ), "got %d\n", WSAGetLastError() );
    ok( !listen( server->s, 5 ), "got %d\n", WSAGetLastError() );
    ok( !getsockname( server->s, (struct sockaddr *)&addr, &len ), "got %d\n", WSAGetLastError() );
    server->port = ntohs( addr.sin_port );
    return CreateThread( NULL, 0, server_proc, server, 0, NULL );
}

static HANDLE start_server( struct server *server, CredHandle *cred )
{
    return start_server_at( INADDR_LOOPBACK, server, cred );
}

static void stop_server( struct server *server, HANDLE thread )
{
    closesocket( server->s );
    WaitForSingleObject( thread, INFINITE );
    CloseHandle( thread );
}

enum how
{
    FROM_START, /* the flags are set before the request is sent */
    ASKED,      /* after the error, for the same request, as a program does that asks its user */
};

static const char *host = "127.0.0.1"; /* by address, so that nobody is logged on automatically */

static DWORD get_answer( HINTERNET ses, WORD port, BOOL secure, const char *path, const char *user, enum how how, BOOL mask,
                         DWORD ignore, char *answer, DWORD answer_size )
{
    DWORD flags = INTERNET_FLAG_KEEP_CONNECTION | INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_NO_COOKIES |
                  INTERNET_FLAG_NO_UI | INTERNET_FLAG_IGNORE_REDIRECT_TO_HTTP | INTERNET_FLAG_IGNORE_REDIRECT_TO_HTTPS, error_mask = INTERNET_ERROR_MASK_COMBINED_SEC_CERT, size, err = 0, value;
    HINTERNET con, req;
    char buf[16];
    BOOL ret;

    if (secure) flags |= INTERNET_FLAG_SECURE;
    if (!user) flags |= INTERNET_FLAG_NO_AUTH;
    con = InternetConnectA( ses, host, port, user, user ? "any" : NULL, INTERNET_SERVICE_HTTP, 0, 0 );
    ok( con != NULL, "got %lu\n", GetLastError() );
    req = HttpOpenRequestA( con, NULL, path, NULL, NULL, NULL, flags, 0 );
    ok( req != NULL, "got %lu\n", GetLastError() );
    if (mask)
    {
        ret = InternetSetOptionA( req, INTERNET_OPTION_ERROR_MASK, &error_mask, sizeof(error_mask) );
        ok( ret, "got %lu\n", GetLastError() );
    }
    if (how == ASKED)
    {
        ret = HttpSendRequestA( req, NULL, 0, NULL, 0 );
        ok( !ret, "unexpected success\n" );
        if (mask) ok( GetLastError() == ERROR_INTERNET_SEC_CERT_ERRORS, "got %lu\n", GetLastError() );
        else ok( GetLastError() == ERROR_INTERNET_INVALID_CA, "got %lu\n", GetLastError() );
    }
    if (ignore)
    {
        size = sizeof(value);
        ret = InternetQueryOptionA( req, INTERNET_OPTION_SECURITY_FLAGS, &value, &size );
        ok( ret, "got %lu\n", GetLastError() );
        value |= ignore;
        ret = InternetSetOptionA( req, INTERNET_OPTION_SECURITY_FLAGS, &value, sizeof(value) );
        ok( ret, "got %lu\n", GetLastError() );
    }
    answer[0] = 0;
    if (!HttpSendRequestA( req, NULL, 0, NULL, 0 )) err = GetLastError();
    else
    {
        ret = InternetReadFile( req, answer, answer_size - 1, &size );
        ok( ret, "got %lu\n", GetLastError() );
        answer[size] = 0;
        /* to the end, so that the connection can be used again */
        while (InternetReadFile( req, buf, sizeof(buf), &size ) && size) {}
    }
    InternetCloseHandle( req );
    InternetCloseHandle( con );
    return err;
}

/* only the scheme changes, on the same port */
static void test_redirect_scheme( CredHandle *handle )
{
    static const struct
    {
        BOOL tls;          /* the first address */
        const char *first, *path, *user;
    }
    tests[] =
    {
        { FALSE, "", "/", NULL },
        { TRUE, "", "/", NULL },
        { FALSE, "", "/basic", "ann" },
        { TRUE, "", "/basic", "ann" },
        { FALSE, "/basic", "/", "ann" },
        { TRUE, "/basic", "/", "ann" },
        { FALSE, "/basic", "/basic", "ann" },
        { TRUE, "/basic", "/basic", "ann" },
    };
    char path[64], answer[64], user[32], scheme[16];
    struct server server;
    unsigned int i, j;
    HANDLE thread;
    HINTERNET ses;
    BOOL tls;
    int number;
    DWORD err;

    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        winetest_push_context( "%s to %s, %s to %s", tests[i].tls ? "https" : "http", tests[i].tls ? "http" : "https",
                               tests[i].first, tests[i].path );
        thread = start_server( &server, handle );
        server.both = TRUE;
        ses = InternetOpenA( "winetest", INTERNET_OPEN_TYPE_DIRECT, NULL, NULL, 0 );
        ok( ses != NULL, "got %lu\n", GetLastError() );

        sprintf( path, "%s%s/to=%u%s", tests[i].first, tests[i].tls ? "" : "/tls", server.port, tests[i].path );
        err = get_answer( ses, server.port, tests[i].tls, path, tests[i].user, tests[i].tls ? FROM_START : ASKED, FALSE, IGNORE_ALL,
                          answer, sizeof(answer) );
        ok( !err, "got %lu\n", err );
        ok( sscanf( answer, "%d %31s %15s", &number, user, scheme ) == 3, "got %s\n", answer );
        ok( !strcmp( scheme, tests[i].tls ? "plain" : "tls" ), "got %s\n", answer );
        ok( !strcmp( user, !strcmp( tests[i].path, "/basic" ) ? "ann:any" : "-" ), "got %s\n", answer );
        /* and then each of them again */
        for (j = 0; j < 4; j++)
        {
            tls = (j & 1) == tests[i].tls;
            err = get_answer( ses, server.port, tls, "/", NULL, FROM_START, FALSE, tls ? IGNORE_ALL : 0, answer, sizeof(answer) );
            ok( !err, "%u: got %lu\n", j, err );
            ok( sscanf( answer, "%d %31s %15s", &number, user, scheme ) == 3 && !strcmp( scheme, tls ? "tls" : "plain" ),
                "%u: got %s\n", j, answer );
        }

        InternetCloseHandle( ses );
        stop_server( &server, thread );
        winetest_pop_context();
    }
}

static void CALLBACK redirect_callback( HINTERNET req, DWORD_PTR context, DWORD status, void *info, DWORD len )
{
    DWORD flags = context;
    BOOL ret;

    if (status != INTERNET_STATUS_REDIRECT) return;
    ret = InternetSetOptionA( req, INTERNET_OPTION_SECURITY_FLAGS, &flags, sizeof(flags) );
    ok( ret, "got %lu\n", GetLastError() );
}

/* which errors are ignored after a redirect */
static void test_redirect_errors( CredHandle *handle )
{
    static const struct
    {
        const char *test;
        BOOL tls, tls_after, same_server;
        DWORD open_flags, ignore, error, callback;
    }
    tests[] =
    {
        { "same server", TRUE, TRUE, TRUE, 0, IGNORE_ALL },
        { "other server", TRUE, TRUE, FALSE, 0, IGNORE_ALL, ERROR_INTERNET_INVALID_CA },
        { "from http, same port", FALSE, TRUE, TRUE, 0, IGNORE_ALL, ERROR_INTERNET_INVALID_CA },
        { "from http, other server", FALSE, TRUE, FALSE, 0, IGNORE_ALL, ERROR_INTERNET_INVALID_CA },
        { "to http", TRUE, FALSE, FALSE, 0, IGNORE_ALL },
        /* these are for the whole request, only the issuer is asked for again */
        { "flags of the request, same server", TRUE, TRUE, TRUE, INTERNET_FLAG_IGNORE_CERT_CN_INVALID, IGNORE_CA },
        { "flags of the request, other server", TRUE, TRUE, FALSE, INTERNET_FLAG_IGNORE_CERT_CN_INVALID, IGNORE_CA, ERROR_INTERNET_INVALID_CA },
        { "flags of the request, from http", FALSE, TRUE, FALSE, INTERNET_FLAG_IGNORE_CERT_CN_INVALID, IGNORE_CA, ERROR_INTERNET_INVALID_CA },
        /* what is set in the callback is lost, it still belongs to the server before */
        { "in the callback", TRUE, TRUE, FALSE, 0, IGNORE_ALL, ERROR_INTERNET_INVALID_CA, IGNORE_ALL },
        { "in the callback, from http", FALSE, TRUE, FALSE, 0, 0, ERROR_INTERNET_INVALID_CA, IGNORE_ALL },
        { "in the callback, from http, same port", FALSE, TRUE, TRUE, 0, 0, ERROR_INTERNET_INVALID_CA, IGNORE_ALL },
    };
    HANDLE thread, other_thread;
    struct server server, other;
    HINTERNET ses, con, req;
    char path[64], answer[64];
    DWORD size, flags;
    unsigned int i;
    BOOL ret;

    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        winetest_push_context( "%s", tests[i].test );
        thread = start_server( &server, handle );
        other_thread = start_server( &other, handle );
        server.both = other.both = TRUE;
        ses = InternetOpenA( "winetest", INTERNET_OPEN_TYPE_DIRECT, NULL, NULL, 0 );
        ok( ses != NULL, "got %lu\n", GetLastError() );
        con = InternetConnectA( ses, "127.0.0.1", server.port, NULL, NULL, INTERNET_SERVICE_HTTP, 0, 0 );
        ok( con != NULL, "got %lu\n", GetLastError() );
        if (tests[i].callback) InternetSetStatusCallbackA( con, redirect_callback );
        sprintf( path, "%s/to=%u/", tests[i].tls_after ? "/tls" : "", tests[i].same_server ? server.port : other.port );
        req = HttpOpenRequestA( con, NULL, path, NULL, NULL, NULL, INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE |
                                INTERNET_FLAG_NO_COOKIES | INTERNET_FLAG_NO_UI | INTERNET_FLAG_NO_AUTH | INTERNET_FLAG_KEEP_CONNECTION |
                                INTERNET_FLAG_IGNORE_REDIRECT_TO_HTTP | INTERNET_FLAG_IGNORE_REDIRECT_TO_HTTPS |
                                (tests[i].tls ? INTERNET_FLAG_SECURE : 0) | tests[i].open_flags, tests[i].callback );
        ok( req != NULL, "got %lu\n", GetLastError() );
        flags = tests[i].ignore;
        ret = InternetSetOptionA( req, INTERNET_OPTION_SECURITY_FLAGS, &flags, sizeof(flags) );
        ok( ret, "got %lu\n", GetLastError() );
        ret = HttpSendRequestA( req, NULL, 0, NULL, 0 );
        if (tests[i].error)
        {
            ok( !ret && GetLastError() == tests[i].error, "got %d, %lu\n", ret, GetLastError() );
            ok( server.requests + other.requests == 1, "got %ld and %ld requests\n", server.requests, other.requests );
            /* now for the new one */
            flags = tests[i].ignore | tests[i].callback;
            ret = InternetSetOptionA( req, INTERNET_OPTION_SECURITY_FLAGS, &flags, sizeof(flags) );
            ok( ret, "got %lu\n", GetLastError() );
            ret = HttpSendRequestA( req, NULL, 0, NULL, 0 );
        }
        ok( ret, "got %lu\n", GetLastError() );
        size = 0;
        ret = InternetReadFile( req, answer, sizeof(answer) - 1, &size );
        ok( ret, "got %lu\n", GetLastError() );
        answer[size] = 0;
        ok( strstr( answer, tests[i].tls_after ? "tls" : "plain" ) != NULL, "got %s\n", answer );
        InternetCloseHandle( req );
        InternetCloseHandle( con );
        InternetCloseHandle( ses );
        stop_server( &server, thread );
        stop_server( &other, other_thread );
        winetest_pop_context();
    }
}

static char proxy_log[64];

/* A proxy whose answer to CONNECT is the number that the name of the host begins with, or none at all for "0". After 200 it is
 * the server itself, which closes without an answer when the name has "silent" in it, and with "once" from the second
 * request on. The log has for each request "C" for CONNECT, "t" for one in the tunnel or "x" for one outside of it,
 * then "a" and "p" for the credentials, and "b" for the content of a POST in the tunnel. */
static DWORD CALLBACK proxy_connection_proc( void *arg )
{
    struct connection conn = *(struct connection *)arg;
    char buf[4096], response[512];
    SecPkgContext_StreamSizes sizes = { 0 };
    CtxtHandle ctx, *tls = NULL;
    SECURITY_STATUS ret;
    BOOL silent = FALSE, once = FALSE;
    unsigned int status;

    free( arg );
    while (receive_request( conn.s, tls, buf, sizeof(buf) ))
    {
        BOOL is_connect = !strncmp( buf, "CONNECT ", 8 ), login = strstr( buf, "\r\nProxy-Authorization: " ) != NULL;

        if (strlen( proxy_log ) < sizeof(proxy_log) - 8)
            sprintf( proxy_log + strlen( proxy_log ), "%s%s%s", is_connect ? "C" : tls ? "t" : "x",
                     strstr( buf, "\r\nAuthorization: " ) ? "a" : "", login ? "p" : "" );
        if (!is_connect)
        {
            if (tls && !strncmp( buf, "POST ", 5 ) && receive_request( conn.s, tls, buf, sizeof(buf) ) && !strcmp( buf, "body" ))
                if (strlen( proxy_log ) < sizeof(proxy_log) - 1) strcat( proxy_log, "b" );
            if (silent) break;
            silent = once;
            send_response( conn.s, tls, &sizes, tls ? "HTTP/1.1 200 OK\r\nContent-Length: 6\r\n\r\nserver" :
                                                      "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nplain" );
            continue;
        }
        if (!(status = atoi( buf + 8 ))) break;
        if (strstr( buf, ".login." )) status = login ? 200 : 407;
        if (status == 200)
        {
            silent = strstr( buf, ".silent." ) != NULL;
            once = strstr( buf, ".once." ) != NULL;
            send_response( conn.s, NULL, &sizes, strstr( buf, ".chunked." ) ?
                           "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n" : "HTTP/1.1 200 OK\r\nSet-Cookie: p=1; path=/\r\n\r\n" );
            if (!server_handshake( conn.server->cred, conn.s, &ctx )) break;
            tls = &ctx;
            ret = QueryContextAttributesW( &ctx, SECPKG_ATTR_STREAM_SIZES, &sizes );
            ok( ret == SEC_E_OK, "got %#lx\n", ret );
            continue;
        }
        sprintf( response, "HTTP/1.1 %u No\r\nSet-Cookie: p=1; path=/\r\nLocation: http://winetest.test/moved\r\n%s: Basic realm=\"winetest\"\r\n"
                 "Content-Length: 5\r\n\r\nproxy", status, status == 407 ? "Proxy-Authenticate" : "WWW-Authenticate" );
        send_response( conn.s, NULL, &sizes, response );
    }
    if (tls) DeleteSecurityContext( tls );
    closesocket( conn.s );
    return 0;
}

/* what a proxy says to CONNECT is not an answer of the server */
static void test_proxy_answers( CredHandle *handle )
{
    static const struct
    {
        const char *host;
        DWORD error, status;
        const char *log, *log_again, *log_post;
    }
    tests[] =
    {
        { "200", 0, 200, "Ct", "Ctt", "Ctb" },
        { "200.chunked", 0, 200, "Ct", "Ctt", "Ctb" },
        { "200.silent", ERROR_HTTP_INVALID_SERVER_RESPONSE, 0, "Ct", NULL, "Ctb" },
        { "200.once", 0, 200, "Ct", "CttCt", "Ctb" },
        { "401", 0, 401, "C", "CC", "C" },
        { "403", 0, 403, "C", "CC", "C" },
        { "502", 0, 502, "C", "CC", "C" },
        { "999", 0, 999, "C", "CC", "C" },
        { "204", ERROR_HTTP_INVALID_SERVER_RESPONSE, 204, "C", "CC", "C" },
        { "299", ERROR_HTTP_INVALID_SERVER_RESPONSE, 299, "C", "CC", "C" },
        { "302", ERROR_HTTP_INVALID_SERVER_RESPONSE, 302, "C", "CC", "C" },
        { "307", ERROR_HTTP_INVALID_SERVER_RESPONSE, 307, "C", "CC", "C" },
        { "0", ERROR_HTTP_INVALID_SERVER_RESPONSE, 0, "C", "CC", "C" },
        /* Windows remembers the login from here on and begins with it */
        { "407.login", 0, 200, "CCpt", "CCptt", "CCptb" },
        { "407", 0, 407, "CCp", NULL, "CCp" },
    };
    INTERNET_BUFFERSA buffers = { sizeof(buffers) };
    char name[64], url[80], proxy[32], answer[64];
    const char *expect;
    DWORD flags, size, status, err;
    HINTERNET ses, con, req;
    struct server server;
    unsigned int i, j;
    HANDLE thread;
    BOOL ret, silent;

    thread = start_server( &server, handle );
    server.proc = proxy_connection_proc;
    sprintf( proxy, "127.0.0.1:%u", server.port );
    buffers.dwBufferTotal = 4;
    for (i = 0; i < ARRAY_SIZE(tests); i++) for (j = 0; j < 2; j++)
    {
        winetest_push_context( "%s, %s", tests[i].host, j ? "POST" : "GET" );
        proxy_log[0] = 0;
        /* a name of its own, so that no tunnel is there */
        sprintf( name, "%s.%s.winetest.test", tests[i].host, j ? "post" : "get" );
        sprintf( url, "https://%s/", name );
        ses = InternetOpenA( "winetest", INTERNET_OPEN_TYPE_PROXY, proxy, "", 0 );
        ok( ses != NULL, "got %lu\n", GetLastError() );
        con = InternetConnectA( ses, name, INTERNET_DEFAULT_HTTPS_PORT, "ann", "any", INTERNET_SERVICE_HTTP, 0, 0 );
        ok( con != NULL, "got %lu\n", GetLastError() );
        req = HttpOpenRequestA( con, j ? "POST" : "GET", "/", NULL, NULL, NULL, INTERNET_FLAG_SECURE | INTERNET_FLAG_RELOAD |
                                INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_KEEP_CONNECTION | INTERNET_FLAG_NO_UI |
                                INTERNET_FLAG_IGNORE_REDIRECT_TO_HTTP, 0 );
        ok( req != NULL, "got %lu\n", GetLastError() );
        size = sizeof(flags);
        ret = InternetQueryOptionA( req, INTERNET_OPTION_SECURITY_FLAGS, &flags, &size );
        ok( ret, "got %lu\n", GetLastError() );
        flags |= IGNORE_ALL;
        ret = InternetSetOptionA( req, INTERNET_OPTION_SECURITY_FLAGS, &flags, sizeof(flags) );
        ok( ret, "got %lu\n", GetLastError() );
        ret = InternetSetOptionA( req, INTERNET_OPTION_PROXY_USERNAME, (void *)"pat", 3 );
        ok( ret, "got %lu\n", GetLastError() );
        ret = InternetSetOptionA( req, INTERNET_OPTION_PROXY_PASSWORD, (void *)"any", 3 );
        ok( ret, "got %lu\n", GetLastError() );

        SetLastError( 0xdeadbeef );
        if (j) ret = HttpSendRequestExA( req, &buffers, NULL, 0, 0 );
        else ret = HttpSendRequestA( req, NULL, 0, NULL, 0 );
        err = ret ? 0 : GetLastError();
        silent = strstr( name, ".silent." ) != NULL;
        ok( err == (j && silent ? 0 : tests[i].error), "got %lu\n", err );
        if (ret && j)
        {
            SetLastError( 0xdeadbeef );
            size = 0;
            ret = InternetWriteFile( req, "body", 4, &size );
            if (tests[i].status == 200 || silent) ok( ret && size == 4, "got %d, error %lu, %lu bytes\n", ret, GetLastError(), size );
            else ok( !ret && GetLastError() == ERROR_INTERNET_INCORRECT_HANDLE_STATE, "got %d, error %lu\n", ret, GetLastError() );
            SetLastError( 0xdeadbeef );
            ret = HttpEndRequestA( req, NULL, 0, 0 );
            err = ret ? 0 : GetLastError();
            ok( err == tests[i].error, "got %lu\n", err );
        }
        size = sizeof(status);
        status = 0;
        ret = HttpQueryInfoA( req, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &status, &size, NULL );
        ok( ret || !tests[i].status, "got %lu\n", GetLastError() );
        ok( status == tests[i].status, "got %lu\n", status );
        if (!err)
        {
            size = 0;
            ret = InternetReadFile( req, answer, sizeof(answer) - 1, &size );
            ok( ret, "got %lu\n", GetLastError() );
            answer[size] = 0;
            ok( !strcmp( answer, status == 200 ? "server" : "" ), "got %s\n", answer );
        }
        expect = j ? tests[i].log_post : tests[i].log;
        ok( !strcmp( proxy_log, expect ) || broken( strchr( expect, 'p' ) && !strcmp( proxy_log, expect + 1 )), "got %s\n", proxy_log );
        size = sizeof(answer);
        ret = InternetGetCookieA( url, NULL, answer, &size );
        ok( !ret, "got a cookie\n" );
        if (ret) InternetSetCookieA( url, "p", "x; path=/; expires=Mon, 01-Jan-2001 00:00:00 GMT" );

        if (j && strstr( name, ".once." ))
        {
            ret = HttpSendRequestExA( req, &buffers, NULL, 0, 0 );
            ok( ret, "got %lu\n", GetLastError() );
            ret = InternetWriteFile( req, "body", 4, &size );
            ok( ret, "got %lu\n", GetLastError() );
            ret = HttpEndRequestA( req, NULL, 0, 0 );
            ok( !ret && GetLastError() == ERROR_INTERNET_FORCE_RETRY, "got %d, error %lu\n", ret, GetLastError() );
            ok( !strcmp( proxy_log, "Ctbtb" ), "got %s\n", proxy_log );
        }
        if (!j && tests[i].log_again)
        {
            /* the second time not without a tunnel either */
            ret = HttpSendRequestA( req, NULL, 0, NULL, 0 );
            err = ret ? 0 : GetLastError();
            ok( err == tests[i].error, "got %lu\n", err );
            ok( !strcmp( proxy_log, tests[i].log_again ), "got %s\n", proxy_log );
            if (InternetGetCookieA( url, NULL, answer, &size ))
                InternetSetCookieA( url, "p", "x; path=/; expires=Mon, 01-Jan-2001 00:00:00 GMT" );
        }
        InternetCloseHandle( req );
        InternetCloseHandle( con );
        InternetCloseHandle( ses );
        winetest_pop_context();
    }
    stop_server( &server, thread );
}

static void test_ignored_errors(void)
{
    static const struct
    {
        const char *test;
        BOOL two_sessions;
        enum how how;
        BOOL mask;
        DWORD ignore;
        DWORD error;
        BOOL same_connection;
    }
    tests[] =
    {
        /* the one who has ignored errors from the start has done so for itself only */
        { "strict", FALSE, FROM_START, FALSE, 0, ERROR_INTERNET_INVALID_CA },
        { "not enough", FALSE, FROM_START, FALSE, IGNORE_CA, ERROR_INTERNET_SEC_CERT_CN_INVALID },
        { "same", FALSE, FROM_START, FALSE, IGNORE_ALL },
        { "masked, strict", FALSE, FROM_START, TRUE, 0, ERROR_INTERNET_INVALID_CA },
        { "strict", TRUE, FROM_START, FALSE, 0, ERROR_INTERNET_INVALID_CA },
        { "same", TRUE, FROM_START, FALSE, IGNORE_ALL },
        /* after the question it counts for the process, by name and port */
        { "asked, strict", FALSE, ASKED, FALSE, 0, 0, TRUE },
        { "asked, masked, strict", FALSE, ASKED, TRUE, 0, 0, TRUE },
        { "asked, strict", TRUE, ASKED, FALSE, 0, 0, TRUE },
        { "asked, masked, strict", TRUE, ASKED, TRUE, 0, 0, TRUE },
    };
    SCHANNEL_CRED cred = { SCHANNEL_CRED_VERSION };
    const CERT_CONTEXT *cert;
    SECURITY_STATUS status;
    struct server server;
    HINTERNET ses, ses2;
    CredHandle handle;
    unsigned int i;
    char answer[64];
    HANDLE thread;
    LONG count;
    DWORD err;

    if (!(cert = create_certificate())) return;
    cred.cCreds = 1;
    cred.paCred = &cert;
    cred.grbitEnabledProtocols = SP_PROT_TLS1_2_SERVER;
    cred.dwFlags = SCH_CRED_NO_SYSTEM_MAPPER;
    status = AcquireCredentialsHandleW( NULL, (WCHAR *)UNISP_NAME_W, SECPKG_CRED_INBOUND, NULL, &cred, NULL, NULL, &handle, NULL );
    ok( status == SEC_E_OK, "got %#lx\n", status );
    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        winetest_push_context( "%s, %s", tests[i].two_sessions ? "two sessions" : "one session", tests[i].test );
        /* a new port each time, of which nothing is known */
        thread = start_server( &server, &handle );
        ses = InternetOpenA( "winetest", INTERNET_OPEN_TYPE_DIRECT, NULL, NULL, 0 );
        ok( ses != NULL, "got %lu\n", GetLastError() );
        ses2 = tests[i].two_sessions ? InternetOpenA( "winetest", INTERNET_OPEN_TYPE_DIRECT, NULL, NULL, 0 ) : ses;

        err = get_answer( ses, server.port, TRUE, "/", NULL, tests[i].how, tests[i].mask, IGNORE_ALL, answer, sizeof(answer) );
        ok( !err, "got %lu\n", err );
        ok( atoi( answer ) == server.connections, "got %s\n", answer );
        count = server.connections;
        err = get_answer( ses2, server.port, TRUE, "/", NULL, FROM_START, FALSE, tests[i].ignore, answer, sizeof(answer) );
        ok( err == tests[i].error, "got %lu, expected %lu\n", err, tests[i].error );
        ok( server.connections == count + !tests[i].same_connection, "got %ld connections after %ld\n", server.connections, count );
        if (tests[i].how == ASKED)
        {
            /* the same server by another name */
            host = "localhost";
            err = get_answer( ses, server.port, TRUE, "/", NULL, FROM_START, FALSE, 0, answer, sizeof(answer) );
            ok( err == ERROR_INTERNET_INVALID_CA, "got %lu\n", err );
            host = "127.0.0.1";
        }

        if (ses2 != ses) InternetCloseHandle( ses2 );
        InternetCloseHandle( ses );
        stop_server( &server, thread );
        winetest_pop_context();
    }
    test_redirect_scheme( &handle );
    test_redirect_errors( &handle );
    test_proxy_answers( &handle );
    FreeCredentialsHandle( &handle );
    CertFreeCertificateContext( cert );
}

static void test_login(void)
{
    static const struct
    {
        const char *test;
        BOOL two_sessions;
        const char *path, *user, *expect;
        BOOL new_connection; /* in Wine, where Windows begins the login on the same one */
    }
    tests[] =
    {
        /* who names nobody gets the connection as it is */
        { "nobody", FALSE, "/", NULL, "ann" },
        { "nobody, login", FALSE, "/login", NULL, "ann" },
        { "same", FALSE, "/login", "ann", "ann" },
        { "another", FALSE, "/login", "bob", "bob", TRUE },
        { "nobody", TRUE, "/", NULL, "ann" },
        { "nobody, login", TRUE, "/login", NULL, "ann" },
        { "same", TRUE, "/login", "ann", "ann" },
        { "another", TRUE, "/login", "bob", "bob", TRUE },
    };
    char answer[64], user[32];
    struct server server;
    HINTERNET ses, ses2, con, req;
    unsigned int i;
    int number, number2;
    HANDLE thread;
    DWORD err, size;
    BOOL ret;

    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        winetest_push_context( "%s, %s", tests[i].two_sessions ? "two sessions" : "one session", tests[i].test );
        thread = start_server( &server, NULL );
        ses = InternetOpenA( "winetest", INTERNET_OPEN_TYPE_DIRECT, NULL, NULL, 0 );
        ok( ses != NULL, "got %lu\n", GetLastError() );
        ses2 = tests[i].two_sessions ? InternetOpenA( "winetest", INTERNET_OPEN_TYPE_DIRECT, NULL, NULL, 0 ) : ses;

        err = get_answer( ses, server.port, FALSE, "/login", "ann", FROM_START, FALSE, 0, answer, sizeof(answer) );
        ok( !err, "got %lu\n", err );
        if (!i && !answer[0] && strcmp( winetest_platform, "windows" ))
        {
            skip( "no NTLM\n" );
            InternetCloseHandle( ses );
            stop_server( &server, thread );
            winetest_pop_context();
            return;
        }
        ok( sscanf( answer, "%d %31s", &number, user ) == 2 && !strcmp( user, "ann" ), "got %s\n", answer );
        err = get_answer( ses2, server.port, FALSE, tests[i].path, tests[i].user, FROM_START, FALSE, 0, answer, sizeof(answer) );
        ok( !err, "got %lu\n", err );
        ok( sscanf( answer, "%d %31s", &number2, user ) == 2 && !strcmp( user, tests[i].expect ), "got %s\n", answer );
        ok( number == number2 || tests[i].new_connection, "got connection %d after %d\n", number2, number );

        if (ses2 != ses) InternetCloseHandle( ses2 );
        InternetCloseHandle( ses );
        stop_server( &server, thread );
        winetest_pop_context();
    }

    /* another user for the same request */
    thread = start_server( &server, NULL );
    ses = InternetOpenA( "winetest", INTERNET_OPEN_TYPE_DIRECT, NULL, NULL, 0 );
    ok( ses != NULL, "got %lu\n", GetLastError() );
    con = InternetConnectA( ses, "127.0.0.1", server.port, "ann", "any", INTERNET_SERVICE_HTTP, 0, 0 );
    ok( con != NULL, "got %lu\n", GetLastError() );
    req = HttpOpenRequestA( con, NULL, "/login", NULL, NULL, NULL, INTERNET_FLAG_KEEP_CONNECTION | INTERNET_FLAG_RELOAD |
                            INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_NO_COOKIES | INTERNET_FLAG_NO_UI, 0 );
    ok( req != NULL, "got %lu\n", GetLastError() );
    for (i = 0; i < 2; i++)
    {
        if (i)
        {
            ret = InternetSetOptionA( req, INTERNET_OPTION_USERNAME, (void *)"bob", 3 );
            ok( ret, "got %lu\n", GetLastError() );
            ret = InternetSetOptionA( req, INTERNET_OPTION_PASSWORD, (void *)"any", 3 );
            ok( ret, "got %lu\n", GetLastError() );
        }
        ret = HttpSendRequestA( req, NULL, 0, NULL, 0 );
        ok( ret, "got %lu\n", GetLastError() );
        size = 0;
        ret = InternetReadFile( req, answer, sizeof(answer) - 1, &size );
        ok( ret, "got %lu\n", GetLastError() );
        answer[size] = 0;
        ok( sscanf( answer, "%d %31s", &number, user ) == 2 && !strcmp( user, i ? "bob" : "ann" ), "got %s\n", answer );
    }
    InternetCloseHandle( req );
    InternetCloseHandle( con );
    InternetCloseHandle( ses );
    stop_server( &server, thread );
}

static void test_redirect_login(void)
{
    static const struct
    {
        const char *test;
        const char *first, *path;
        BOOL same_server;
        const char *header;
        DWORD status;
        const char *expect;
    }
    tests[] =
    {
        /* the first server that asks gets the name and the password, and no other one */
        { "asked, not asked", "/basic", "/", FALSE, NULL, 200, "-" },
        { "asked, asked", "/basic", "/basic", FALSE, NULL, 401 },
        { "not asked, asked", "", "/basic", FALSE, NULL, 200, "ann:any" },
        { "asked, not asked", "/basic", "/", TRUE, NULL, 200, "-" },
        { "asked, asked", "/basic", "/basic", TRUE, NULL, 200, "ann:any" },
        { "not asked, asked", "", "/basic", TRUE, NULL, 200, "ann:any" },
        { "header of the program", "", "/", FALSE, "Authorization: Basic b3duOng=\r\n", 200, "-" },
        { "header of the program", "", "/", TRUE, "Authorization: Basic b3duOng=\r\n", 200, "-" },
        { "NTLM, not asked, asked", "", "/login", FALSE, NULL, 200, "ann" },
        { "NTLM, asked, not asked", "/login", "/", FALSE, NULL, 200, "-" },
        { "NTLM, asked, asked", "/login", "/login", FALSE, NULL, 401 },
        { "NTLM, asked, asked, cached", "/login", "/login", FALSE, NULL, 200, "bob" },
        { "Basic, asked, asked, cached", "/basic", "/basic", FALSE, NULL, 200, "bob:any" },
        { "Basic, asked, not asked, cached", "/basic", "/", FALSE, NULL, 200, "-" },
        /* bob's connection is still there */
        { "NTLM, asked, not asked, kept", "/login", "/", FALSE, NULL, 200, "bob" },
        { "NTLM, asked, asked, kept", "/login", "/login", FALSE, NULL, 200, "bob" },
        { "NTLM, not asked, not asked, kept", "", "/", FALSE, NULL, 200, "-" },
        { "NTLM, not asked, asked, kept", "", "/login", FALSE, NULL, 200, "ann" },
        { "NTLM, asked, Basic, asked", "/basic", "/login", FALSE, NULL, 401 },
        /* a name in the new address counts for nothing */
        { "named, asked", "/basic/named", "/basic", FALSE, NULL, 401 },
        { "named, not asked, asked", "/named", "/basic", FALSE, NULL, 200, "ann:any" },
        /* there is no proxy */
        { "proxy", NULL, "/proxy", FALSE, NULL, 407 },
    };
    struct server server, other;
    HANDLE thread, other_thread;
    char path[64], answer[64], user[32];
    DWORD status, size;
    HINTERNET ses, con, req;
    unsigned int i;
    LONG count;
    int number;
    BOOL ret;

    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        winetest_push_context( "%s, %s server", tests[i].test, tests[i].same_server ? "same" : "other" );
        thread = start_server( &server, NULL );
        other_thread = start_server( &other, NULL );
        ses = InternetOpenA( "winetest", INTERNET_OPEN_TYPE_DIRECT, NULL, NULL, 0 );
        ok( ses != NULL, "got %lu\n", GetLastError() );
        if (strstr( tests[i].test, "cached" ) || strstr( tests[i].test, "kept" ))
        {
            sprintf( path, "%s%s", tests[i].test[0] == 'N' ? "/login" : "/basic", strstr( tests[i].test, "kept" ) ? "" : "/close" );
            status = get_answer( ses, other.port, FALSE, path, "bob", FROM_START, FALSE, 0, answer, sizeof(answer) );
            ok( !status, "got %lu\n", status );
        }
        con = InternetConnectA( ses, "127.0.0.1", server.port, "ann", "any", INTERNET_SERVICE_HTTP, 0, 0 );
        ok( con != NULL, "got %lu\n", GetLastError() );
        if (tests[i].first) sprintf( path, "%s/to=%u%s", tests[i].first, tests[i].same_server ? server.port : other.port, tests[i].path );
        else strcpy( path, tests[i].path );
        req = HttpOpenRequestA( con, NULL, path, NULL, NULL, NULL, INTERNET_FLAG_KEEP_CONNECTION | INTERNET_FLAG_RELOAD |
                                INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_NO_COOKIES | INTERNET_FLAG_NO_UI, 0 );
        ok( req != NULL, "got %lu\n", GetLastError() );
        ret = InternetSetOptionA( req, INTERNET_OPTION_PROXY_USERNAME, (void *)"ann", 3 );
        ok( ret, "got %lu\n", GetLastError() );
        ret = InternetSetOptionA( req, INTERNET_OPTION_PROXY_PASSWORD, (void *)"any", 3 );
        ok( ret, "got %lu\n", GetLastError() );
        ret = HttpSendRequestA( req, tests[i].header, -1, NULL, 0 );
        ok( ret, "got %lu\n", GetLastError() );
        size = sizeof(status);
        status = 0;
        ret = HttpQueryInfoA( req, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &status, &size, NULL );
        ok( ret, "got %lu\n", GetLastError() );
        size = 0;
        ret = InternetReadFile( req, answer, sizeof(answer) - 1, &size );
        ok( ret, "got %lu\n", GetLastError() );
        answer[size] = 0;
        if (!strncmp( tests[i].test, "NTLM", 4 ) && tests[i].expect && !answer[0] && strcmp( winetest_platform, "windows" )) skip( "no NTLM\n" );
        else
        {
            ok( status == tests[i].status, "got %lu\n", status );
            if (tests[i].expect)
                ok( sscanf( answer, "%d %31s", &number, user ) == 2 && (!strcmp( user, tests[i].expect ) ||
                    broken( strstr( tests[i].test, "kept" ) && !strcmp( user, "ann" ))) /* signs in without being asked */,
                    "got %s\n", answer );
        }
        InternetCloseHandle( req );

        /* the next one goes to the first server again */
        count = server.requests;
        req = HttpOpenRequestA( con, NULL, "/", NULL, NULL, NULL, INTERNET_FLAG_KEEP_CONNECTION | INTERNET_FLAG_RELOAD |
                                INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_NO_COOKIES | INTERNET_FLAG_NO_UI, 0 );
        ok( req != NULL, "got %lu\n", GetLastError() );
        ret = HttpSendRequestA( req, NULL, 0, NULL, 0 );
        ok( ret, "got %lu\n", GetLastError() );
        ok( server.requests == count + 1, "got %ld requests after %ld\n", server.requests, count );
        InternetCloseHandle( req );

        InternetCloseHandle( con );
        InternetCloseHandle( ses );
        stop_server( &server, thread );
        stop_server( &other, other_thread );
        winetest_pop_context();
    }
}

static void test_cookies(void)
{
    static const char gone[] = "x; path=/; expires=Mon, 01-Jan-2001 00:00:00 GMT";
    static const struct
    {
        const char *test;
        const char *cookie, *other_cookie; /* what is stored for the two servers */
        const char *path;                  /* followed by a redirect with "/to=" */
        BOOL same_server;
        const char *header;
        DWORD flags;
        const char *again;                 /* a request in between, then the same one again */
        const char *expect;
    }
    tests[] =
    {
        { "other server", "1", NULL, "/second/to=", FALSE, NULL, 0, NULL, "[a=1][]" },
        { "other server with one", "1", "2", "/second/to=", FALSE, NULL, 0, NULL, "[a=1][a=2]" },
        { "same server", "1", NULL, "/to=", TRUE, NULL, 0, NULL, "[a=1][a=1]" },
        { "same server, changed", "1", NULL, "/set=a=7/to=", TRUE, NULL, 0, NULL, "[a=1][a=7]" },
        { "same server, deleted", "1", NULL, "/del=a/to=", TRUE, NULL, 0, NULL, "[a=1][]" },
        { "login, changed", "1", NULL, "/basic/set=a=7", TRUE, NULL, 0, NULL, "[a=1][a=7]" },
        { "login, deleted", "1", NULL, "/basic/del=a", TRUE, NULL, 0, NULL, "[a=1][]" },
        { "again, deleted", "1", NULL, "/", TRUE, NULL, 0, "/del=a", "[a=1][a=1][]" },
        /* one that the program has written is sent only when it does all of it */
        { "header", NULL, NULL, "/second/to=", FALSE, "Cookie: p=9\r\n", 0, NULL, "[][]" },
        { "header, stored", "1", "2", "/second/to=", FALSE, "Cookie: p=9\r\n", 0, NULL, "[a=1][a=2]" },
        { "header, no cookies", "1", "2", "/second/to=", FALSE, "Cookie: p=9\r\n", INTERNET_FLAG_NO_COOKIES, NULL, "[p=9][p=9]" },
    };
    HANDLE thread, other_thread;
    struct server server, other;
    HINTERNET ses, con, req, req2;
    unsigned int i;
    char path[64];
    BOOL ret;

    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        winetest_push_context( "%s", tests[i].test );
        thread = start_server( &server, NULL );
        other_thread = start_server_at( INADDR_LOOPBACK + 1, &other, NULL );
        /* they are for the host, whatever the port, and not written to the disk */
        ret = InternetSetCookieA( "http://127.0.0.1/", "a", tests[i].cookie ? tests[i].cookie : gone );
        ok( ret, "got %lu\n", GetLastError() );
        ret = InternetSetCookieA( "http://127.0.0.2/", "a", tests[i].other_cookie ? tests[i].other_cookie : gone );
        ok( ret, "got %lu\n", GetLastError() );
        cookie_log[0] = 0;

        ses = InternetOpenA( "winetest", INTERNET_OPEN_TYPE_DIRECT, NULL, NULL, 0 );
        ok( ses != NULL, "got %lu\n", GetLastError() );
        con = InternetConnectA( ses, "127.0.0.1", server.port, "ann", "any", INTERNET_SERVICE_HTTP, 0, 0 );
        ok( con != NULL, "got %lu\n", GetLastError() );
        strcpy( path, tests[i].path );
        if (strstr( path, "/to=" )) sprintf( path + strlen( path ), "%u/", tests[i].same_server ? server.port : other.port );
        req = HttpOpenRequestA( con, NULL, path, NULL, NULL, NULL, INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE |
                                INTERNET_FLAG_KEEP_CONNECTION | INTERNET_FLAG_NO_UI | tests[i].flags, 0 );
        ok( req != NULL, "got %lu\n", GetLastError() );
        ret = HttpSendRequestA( req, tests[i].header, -1, NULL, 0 );
        ok( ret, "got %lu\n", GetLastError() );
        if (tests[i].again)
        {
            req2 = HttpOpenRequestA( con, NULL, tests[i].again, NULL, NULL, NULL, INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE |
                                     INTERNET_FLAG_NO_UI, 0 );
            ok( req2 != NULL, "got %lu\n", GetLastError() );
            ret = HttpSendRequestA( req2, NULL, 0, NULL, 0 );
            ok( ret, "got %lu\n", GetLastError() );
            InternetCloseHandle( req2 );
            ret = HttpSendRequestA( req, NULL, 0, NULL, 0 );
            ok( ret, "got %lu\n", GetLastError() );
        }
        ok( !strcmp( cookie_log, tests[i].expect ), "got %s\n", cookie_log );
        InternetCloseHandle( req );
        InternetCloseHandle( con );
        InternetCloseHandle( ses );
        InternetSetCookieA( "http://127.0.0.1/", "a", gone );
        InternetSetCookieA( "http://127.0.0.2/", "a", gone );
        stop_server( &server, thread );
        stop_server( &other, other_thread );
        winetest_pop_context();
    }
}

START_TEST(certificate)
{
    WSADATA data;
    HCRYPTPROV prov;
    BOOL ret;

    WSAStartup( MAKEWORD(2, 2), &data );
    test_login();
    test_redirect_login();
    test_cookies();
    swprintf( container, ARRAY_SIZE(container), L"winetest-wininet-%lu", GetCurrentProcessId() );
    /* one of a run that was cut off */
    CryptAcquireContextW( &prov, container, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_DELETEKEYSET );
    ret = CryptAcquireContextW( &prov, container, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_NEWKEYSET );
    if (ret)
    {
        HCRYPTKEY key;

        ret = CryptGenKey( prov, AT_KEYEXCHANGE, 2048 << 16, &key );
        ok( ret, "got %#lx\n", GetLastError() );
        CryptDestroyKey( key );
        CryptReleaseContext( prov, 0 );
        test_ignored_errors();
        CryptAcquireContextW( &prov, container, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_DELETEKEYSET );
    }
    else ok( 0, "got %#lx\n", GetLastError() );
    WSACleanup();
}
