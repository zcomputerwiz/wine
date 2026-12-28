/*
 * Tests for what WinHTTP says about a certificate that it refuses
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

#define COBJMACROS
#define SECURITY_WIN32
#include <stdarg.h>
#include <windef.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <schannel.h>
#include <winhttp.h>
#include <wincrypt.h>
#include <sspi.h>
#include <httprequest.h>
#include <httprequestid.h>

#include "wine/test.h"

#define FLAG_CA           WINHTTP_CALLBACK_STATUS_FLAG_INVALID_CA
#define FLAG_NAME         WINHTTP_CALLBACK_STATUS_FLAG_CERT_CN_INVALID
#define FLAG_DATE         WINHTTP_CALLBACK_STATUS_FLAG_CERT_DATE_INVALID
#define FLAG_USAGE        WINHTTP_CALLBACK_STATUS_FLAG_CERT_WRONG_USAGE
#define FLAG_INVALID      WINHTTP_CALLBACK_STATUS_FLAG_INVALID_CERT
#define FLAG_REVOCATION   WINHTTP_CALLBACK_STATUS_FLAG_CERT_REV_FAILED
#define FLAG_CHANNEL      WINHTTP_CALLBACK_STATUS_FLAG_SECURITY_CHANNEL_ERROR

#define IGNORE_CA         SECURITY_FLAG_IGNORE_UNKNOWN_CA
#define IGNORE_NAME       SECURITY_FLAG_IGNORE_CERT_CN_INVALID
#define IGNORE_DATE       SECURITY_FLAG_IGNORE_CERT_DATE_INVALID
#define IGNORE_USAGE      SECURITY_FLAG_IGNORE_CERT_WRONG_USAGE
#define IGNORE_ALL        (IGNORE_CA | IGNORE_NAME | IGNORE_DATE | IGNORE_USAGE)

enum server_mode
{
    MODE_TLS,
    MODE_CLOSE,     /* takes the first message and closes the connection */
    MODE_RESET,     /* the same with a reset */
    MODE_PLAIN,     /* answers in plain HTTP */
    MODE_KEEP,      /* answers requests, and keeps the connections */
};

struct server
{
    SOCKET s;
    enum server_mode mode;
    CredHandle cred;
    WORD port;
    LONG handshakes;
};

static WCHAR container[64];
static BOOL check_revocation;
static BOOL server_may_fail; /* the client asks for a protocol that the server hasn't got */

static const CERT_CONTEXT *create_certificate( const WCHAR *name, const char *usage, BOOL expired, BOOL ca, BYTE key_usage,
                                               BOOL unknown )
{
    WCHAR provider[] = MS_ENH_RSA_AES_PROV_W, subject[64];
    CRYPT_KEY_PROV_INFO key = { container, provider, PROV_RSA_AES, 0, 0, NULL, AT_KEYEXCHANGE };
    CRYPT_ALGORITHM_IDENTIFIER algorithm = { (char *)szOID_RSA_SHA256RSA };
    CERT_ALT_NAME_ENTRY alt_name = { CERT_ALT_NAME_DNS_NAME };
    CERT_ALT_NAME_INFO alt_names = { 1, &alt_name };
    CERT_ENHKEY_USAGE usages = { 1, (char **)&usage };
    CERT_BASIC_CONSTRAINTS2_INFO constraints = { TRUE };
    CRYPT_BIT_BLOB key_usages = { 1, &key_usage };
    BYTE subject_buf[128], alt_buf[128], usage_buf[64], constraints_buf[16], key_usage_buf[16];
    CERT_NAME_BLOB subject_blob = { sizeof(subject_buf), subject_buf };
    static BYTE null[] = { 5, 0 };
    CERT_EXTENSION ext[5] = {{ (char *)szOID_SUBJECT_ALT_NAME2 }, { (char *)szOID_ENHANCED_KEY_USAGE }};
    CERT_EXTENSIONS exts = { 2, ext };
    const CERT_CONTEXT *cert;
    SYSTEMTIME from, to;
    DWORD size;
    BOOL ret;

    alt_name.pwszDNSName = (WCHAR *)name;
    size = sizeof(alt_buf);
    ret = CryptEncodeObjectEx( X509_ASN_ENCODING, X509_ALTERNATE_NAME, &alt_names, 0, NULL, alt_buf, &size );
    ok( ret, "got %#lx\n", GetLastError() );
    ext[0].Value.pbData = alt_buf;
    ext[0].Value.cbData = size;

    size = sizeof(usage_buf);
    ret = CryptEncodeObjectEx( X509_ASN_ENCODING, X509_ENHANCED_KEY_USAGE, &usages, 0, NULL, usage_buf, &size );
    ok( ret, "got %#lx\n", GetLastError() );
    ext[1].Value.pbData = usage_buf;
    ext[1].Value.cbData = size;

    if (ca)
    {
        size = sizeof(constraints_buf);
        ret = CryptEncodeObjectEx( X509_ASN_ENCODING, X509_BASIC_CONSTRAINTS2, &constraints, 0, NULL, constraints_buf, &size );
        ok( ret, "got %#lx\n", GetLastError() );
        ext[exts.cExtension].pszObjId = (char *)szOID_BASIC_CONSTRAINTS2;
        ext[exts.cExtension].Value.pbData = constraints_buf;
        ext[exts.cExtension++].Value.cbData = size;
    }
    if (key_usage)
    {
        size = sizeof(key_usage_buf);
        ret = CryptEncodeObjectEx( X509_ASN_ENCODING, X509_KEY_USAGE, &key_usages, 0, NULL, key_usage_buf, &size );
        ok( ret, "got %#lx\n", GetLastError() );
        ext[exts.cExtension].pszObjId = (char *)szOID_KEY_USAGE;
        ext[exts.cExtension].Value.pbData = key_usage_buf;
        ext[exts.cExtension++].Value.cbData = size;
    }

    if (unknown)
    {
        ext[exts.cExtension].pszObjId = (char *)"1.2.3.4.5";
        ext[exts.cExtension].fCritical = TRUE;
        ext[exts.cExtension].Value.pbData = null;
        ext[exts.cExtension++].Value.cbData = sizeof(null);
    }

    swprintf( subject, ARRAY_SIZE(subject), L"CN=%s", name );
    ret = CertStrToNameW( X509_ASN_ENCODING, subject, CERT_X500_NAME_STR, NULL, subject_buf, &subject_blob.cbData, NULL );
    ok( ret, "got %#lx\n", GetLastError() );

    GetSystemTime( &from );
    from.wDay = 1;
    to = from;
    from.wYear -= 3;
    if (expired) to.wYear -= 2;
    else to.wYear += 2;
    cert = CertCreateSelfSignCertificate( 0, &subject_blob, 0, &key, &algorithm, &from, &to, &exts );
    ok( cert != NULL, "got %#lx\n", GetLastError() );
    return cert;
}

/* returns when the handshake is done, or when the client has gone */
static BOOL server_handshake( struct server *server, SOCKET c, CtxtHandle *ctx )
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
        status = AcceptSecurityContext( &server->cred, have_ctx ? ctx : NULL, &in_desc,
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
    ok( status == SEC_E_OK || server_may_fail, "got %#lx\n", status );
    return have_ctx;
}

struct connection
{
    struct server *server;
    SOCKET s;
};

static DWORD CALLBACK keep_proc( void *arg )
{
    static const char response[] = "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok";
    struct connection *conn = arg;
    struct server *server = conn->server;
    SecPkgContext_StreamSizes sizes;
    SecBuffer bufs[4];
    SecBufferDesc desc = { SECBUFFER_VERSION, 4, bufs };
    SECURITY_STATUS status;
    SOCKET s = conn->s;
    char buf[4096];
    CtxtHandle ctx;
    DWORD len = 0;
    int ret;

    free( conn );
    if (server_handshake( server, s, &ctx ))
    {
        InterlockedIncrement( &server->handshakes );
        status = QueryContextAttributesW( &ctx, SECPKG_ATTR_STREAM_SIZES, &sizes );
        ok( status == SEC_E_OK, "got %#lx\n", status );
        while (len < sizeof(buf) && (ret = recv( s, buf + len, sizeof(buf) - len, 0 )) > 0)
        {
            /* a request is one record */
            len += ret;
            memset( bufs, 0, sizeof(bufs) );
            bufs[0].BufferType = SECBUFFER_DATA;
            bufs[0].pvBuffer = buf;
            bufs[0].cbBuffer = len;
            status = DecryptMessage( &ctx, &desc, 0, NULL );
            if (status == SEC_E_INCOMPLETE_MESSAGE) continue;
            if (status != SEC_E_OK) break; /* the end, too */
            len = 0;

            memset( bufs, 0, sizeof(bufs) );
            bufs[0].BufferType = SECBUFFER_STREAM_HEADER;
            bufs[0].pvBuffer = buf;
            bufs[0].cbBuffer = sizes.cbHeader;
            bufs[1].BufferType = SECBUFFER_DATA;
            bufs[1].pvBuffer = buf + sizes.cbHeader;
            bufs[1].cbBuffer = sizeof(response) - 1;
            bufs[2].BufferType = SECBUFFER_STREAM_TRAILER;
            bufs[2].pvBuffer = buf + sizes.cbHeader + sizeof(response) - 1;
            bufs[2].cbBuffer = sizes.cbTrailer;
            memcpy( bufs[1].pvBuffer, response, sizeof(response) - 1 );
            status = EncryptMessage( &ctx, 0, &desc, 0 );
            ok( status == SEC_E_OK, "got %#lx\n", status );
            send( s, buf, bufs[0].cbBuffer + bufs[1].cbBuffer + bufs[2].cbBuffer, 0 );
        }
        DeleteSecurityContext( &ctx );
    }
    closesocket( s );
    return 0;
}

static DWORD CALLBACK server_proc( void *arg )
{
    static const char response[] = "HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\n\r\n";
    struct linger linger = { 1, 0 };
    struct server *server = arg;
    DWORD timeout = 10000, count = 0;
    HANDLE threads[8];
    struct connection *conn;
    CtxtHandle ctx;
    char buf[1024];
    SOCKET c;

    while ((c = accept( server->s, NULL, NULL )) != INVALID_SOCKET)
    {
        setsockopt( c, SOL_SOCKET, SO_RCVTIMEO, (char *)&timeout, sizeof(timeout) );
        if (server->mode == MODE_KEEP)
        {
            if (count == ARRAY_SIZE(threads))
            {
                ok( 0, "too many connections\n" );
                closesocket( c );
                continue;
            }
            conn = malloc( sizeof(*conn) );
            conn->server = server;
            conn->s = c;
            threads[count++] = CreateThread( NULL, 0, keep_proc, conn, 0, NULL );
            continue;
        }
        if (server->mode == MODE_TLS)
        {
            if (server_handshake( server, c, &ctx )) DeleteSecurityContext( &ctx );
        }
        else
        {
            recv( c, buf, sizeof(buf), 0 );
            if (server->mode == MODE_PLAIN) send( c, response, sizeof(response) - 1, 0 );
            if (server->mode == MODE_RESET)
            {
                setsockopt( c, SOL_SOCKET, SO_LINGER, (char *)&linger, sizeof(linger) );
                closesocket( c );
                continue;
            }
        }
        shutdown( c, SD_SEND );
        while (recv( c, buf, sizeof(buf), 0 ) > 0) {}
        closesocket( c );
    }
    while (count)
    {
        WaitForSingleObject( threads[--count], INFINITE );
        CloseHandle( threads[count] );
    }
    return 0;
}

static HANDLE start_server( struct server *server, enum server_mode mode, const CERT_CONTEXT *cert )
{
    SCHANNEL_CRED cred = { SCHANNEL_CRED_VERSION };
    struct sockaddr_in6 addr = { AF_INET6 };
    int off = 0, len = sizeof(addr), ret;
    SECURITY_STATUS status;

    server->mode = mode;
    server->handshakes = 0;
    if (mode == MODE_TLS || mode == MODE_KEEP)
    {
        cred.cCreds = 1;
        cred.paCred = &cert;
        cred.grbitEnabledProtocols = SP_PROT_TLS1_2_SERVER;
        cred.dwFlags = SCH_CRED_NO_SYSTEM_MAPPER;
        status = AcquireCredentialsHandleW( NULL, (WCHAR *)UNISP_NAME_W, SECPKG_CRED_INBOUND, NULL, &cred, NULL, NULL,
                                            &server->cred, NULL );
        ok( status == SEC_E_OK, "got %#lx\n", status );
        if (status != SEC_E_OK) return NULL;
    }

    /* "localhost" can be either address */
    server->s = socket( AF_INET6, SOCK_STREAM, 0 );
    ret = setsockopt( server->s, IPPROTO_IPV6, IPV6_V6ONLY, (char *)&off, sizeof(off) );
    if (!ret) ret = bind( server->s, (struct sockaddr *)&addr, sizeof(addr) );
    if (!ret) ret = listen( server->s, 5 );
    if (!ret) ret = getsockname( server->s, (struct sockaddr *)&addr, &len );
    if (ret)
    {
        skip( "no server, error %d\n", WSAGetLastError() );
        closesocket( server->s );
        if (mode == MODE_TLS || mode == MODE_KEEP) FreeCredentialsHandle( &server->cred );
        return NULL;
    }
    server->port = ntohs( addr.sin6_port );
    return CreateThread( NULL, 0, server_proc, server, 0, NULL );
}

static void stop_server( struct server *server, HANDLE thread )
{
    closesocket( server->s );
    ok( !WaitForSingleObject( thread, 20000 ), "the server doesn't end\n" );
    CloseHandle( thread );
    if (server->mode == MODE_TLS || server->mode == MODE_KEEP) FreeCredentialsHandle( &server->cred );
}

struct result
{
    HANDLE event;
    DWORD failure, count, error, api;
};

static void CALLBACK callback( HINTERNET handle, DWORD_PTR ctx, DWORD status, void *buf, DWORD len )
{
    struct result *result = (struct result *)ctx;

    switch (status)
    {
    case WINHTTP_CALLBACK_STATUS_SECURE_FAILURE:
        ok( len == sizeof(DWORD), "got %lu\n", len );
        ok( result->error == 0xdeadbeef, "the error came first\n" );
        result->failure = *(DWORD *)buf;
        result->count++;
        break;
    case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR:
        result->error = ((WINHTTP_ASYNC_RESULT *)buf)->dwError;
        result->api = ((WINHTTP_ASYNC_RESULT *)buf)->dwResult;
        SetEvent( result->event );
        break;
    case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
        result->error = 0;
        SetEvent( result->event );
        break;
    }
}

static void send_request( WORD port, DWORD ignore, BOOL async, DWORD expect_failure, DWORD expect_error )
{
    struct result result = { NULL, 0, 0, 0xdeadbeef };
    DWORD_PTR context = (DWORD_PTR)&result;
    DWORD err;
    HINTERNET ses, con, req;
    BOOL ret;

    winetest_push_context( "ignore %#lx, async %d", ignore, async );
    result.event = CreateEventW( NULL, FALSE, FALSE, NULL );
    ses = WinHttpOpen( L"winetest", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, async ? WINHTTP_FLAG_ASYNC : 0 );
    ok( ses != NULL, "got %lu\n", GetLastError() );
    con = WinHttpConnect( ses, L"localhost", port, 0 );
    ok( con != NULL, "got %lu\n", GetLastError() );
    req = WinHttpOpenRequest( con, NULL, L"/", NULL, NULL, NULL, WINHTTP_FLAG_SECURE );
    ok( req != NULL, "got %lu\n", GetLastError() );
    ret = WinHttpSetOption( req, WINHTTP_OPTION_SECURITY_FLAGS, &ignore, sizeof(ignore) );
    ok( ret, "got %lu\n", GetLastError() );
    if (check_revocation)
    {
        DWORD feature = WINHTTP_ENABLE_SSL_REVOCATION;

        ret = WinHttpSetOption( req, WINHTTP_OPTION_ENABLE_FEATURE, &feature, sizeof(feature) );
        ok( ret, "got %lu\n", GetLastError() );
    }
    ret = WinHttpSetOption( req, WINHTTP_OPTION_CONTEXT_VALUE, &context, sizeof(context) );
    ok( ret, "got %lu\n", GetLastError() );
    WinHttpSetStatusCallback( req, callback, WINHTTP_CALLBACK_FLAG_SECURE_FAILURE | WINHTTP_CALLBACK_FLAG_REQUEST_ERROR |
                              WINHTTP_CALLBACK_FLAG_SENDREQUEST_COMPLETE, 0 );

    SetLastError( 0xdeadbeef );
    ret = WinHttpSendRequest( req, NULL, 0, NULL, 0, 0, context );
    err = ret ? 0 : GetLastError();
    if (async)
    {
        ok( ret, "got %lu\n", err );
        ok( !WaitForSingleObject( result.event, 30000 ), "timeout\n" );
        err = result.error;
        if (err) ok( result.api == API_SEND_REQUEST, "got %lu\n", result.api );
    }
    ok( err == expect_error, "got error %lu, expected %lu\n", err, expect_error );
    ok( result.failure == expect_failure, "got reasons %#lx, expected %#lx\n", result.failure, expect_failure );
    ok( result.count == !!expect_failure, "got %lu calls\n", result.count );

    WinHttpSetStatusCallback( req, NULL, WINHTTP_CALLBACK_FLAG_ALL_NOTIFICATIONS, 0 );
    WinHttpCloseHandle( req );
    WinHttpCloseHandle( con );
    WinHttpCloseHandle( ses );
    CloseHandle( result.event );
    winetest_pop_context();
}

/* The object has no callback for the reasons, but an error for each of them. */
static void send_IWinHttpRequest( WORD port, DWORD ignore, DWORD expect_error )
{
    VARIANT async, body, value;
    BSTR method, url;
    IWinHttpRequest *req;
    WCHAR buf[64];
    HRESULT hr;

    winetest_push_context( "IWinHttpRequest, ignore %#lx", ignore );
    hr = CoCreateInstance( &CLSID_WinHttpRequest, NULL, CLSCTX_INPROC_SERVER, &IID_IWinHttpRequest, (void **)&req );
    ok( hr == S_OK, "got %#lx\n", hr );
    hr = IWinHttpRequest_SetProxy( req, HTTPREQUEST_PROXYSETTING_DIRECT, (VARIANT){ .vt = VT_ERROR }, (VARIANT){ .vt = VT_ERROR } );
    ok( hr == S_OK, "got %#lx\n", hr );
    swprintf( buf, ARRAY_SIZE(buf), L"https://localhost:%u/", port );
    method = SysAllocString( L"GET" );
    url = SysAllocString( buf );
    V_VT( &async ) = VT_BOOL;
    V_BOOL( &async ) = VARIANT_FALSE;
    hr = IWinHttpRequest_Open( req, method, url, async );
    ok( hr == S_OK, "got %#lx\n", hr );
    V_VT( &value ) = VT_I4;
    V_I4( &value ) = ignore;
    hr = IWinHttpRequest_put_Option( req, WinHttpRequestOption_SslErrorIgnoreFlags, value );
    ok( hr == S_OK, "got %#lx\n", hr );
    V_VT( &body ) = VT_ERROR;
    hr = IWinHttpRequest_Send( req, body );
    ok( hr == HRESULT_FROM_WIN32( expect_error ), "got %#lx, expected error %lu\n", hr, expect_error );
    IWinHttpRequest_Release( req );
    SysFreeString( method );
    SysFreeString( url );
    winetest_pop_context();
}

static void test_refused_certificates(void)
{
    static const struct
    {
        const char *test;
        const WCHAR *name;
        const char *usage;
        BOOL expired;
        struct { DWORD ignore, failure, object_error; } requests[5];
        BOOL ca;
        BYTE key_usage;
        BOOL unknown;
    }
    tests[] =
    {
        { "unknown issuer", L"localhost", szOID_PKIX_KP_SERVER_AUTH, FALSE,
          {{ 0, FLAG_CA, ERROR_WINHTTP_SECURE_INVALID_CA },
           { IGNORE_NAME | IGNORE_DATE | IGNORE_USAGE, FLAG_CA, ERROR_WINHTTP_SECURE_INVALID_CA }}},
        { "another name", L"other.example", szOID_PKIX_KP_SERVER_AUTH, FALSE,
          {{ 0, FLAG_CA | FLAG_NAME, ERROR_WINHTTP_SECURE_INVALID_CA },
           { IGNORE_CA, FLAG_NAME, ERROR_WINHTTP_SECURE_CERT_CN_INVALID },
           { IGNORE_NAME, FLAG_CA, ERROR_WINHTTP_SECURE_INVALID_CA }}},
        { "expired", L"localhost", szOID_PKIX_KP_SERVER_AUTH, TRUE,
          {{ 0, FLAG_CA | FLAG_DATE, ERROR_WINHTTP_SECURE_INVALID_CA },
           { IGNORE_CA, FLAG_DATE, ERROR_WINHTTP_SECURE_CERT_DATE_INVALID },
           { IGNORE_DATE, FLAG_CA, ERROR_WINHTTP_SECURE_INVALID_CA }}},
        { "another usage", L"localhost", szOID_PKIX_KP_CLIENT_AUTH, FALSE,
          {{ 0, FLAG_CA | FLAG_USAGE, ERROR_WINHTTP_SECURE_CERT_WRONG_USAGE },
           { IGNORE_CA, FLAG_USAGE, ERROR_WINHTTP_SECURE_CERT_WRONG_USAGE },
           { IGNORE_USAGE, FLAG_CA, ERROR_WINHTTP_SECURE_INVALID_CA }}},
        { "everything", L"other.example", szOID_PKIX_KP_CLIENT_AUTH, TRUE,
          {{ 0, FLAG_CA | FLAG_NAME | FLAG_DATE | FLAG_USAGE, ERROR_WINHTTP_SECURE_CERT_WRONG_USAGE },
           { IGNORE_CA | IGNORE_USAGE, FLAG_NAME | FLAG_DATE, ERROR_WINHTTP_SECURE_CERT_CN_INVALID },
           { IGNORE_CA | IGNORE_USAGE | IGNORE_NAME, FLAG_DATE, ERROR_WINHTTP_SECURE_CERT_DATE_INVALID },
           { IGNORE_DATE | IGNORE_USAGE | IGNORE_NAME, FLAG_CA, ERROR_WINHTTP_SECURE_INVALID_CA }}},
        /* a server signs no certificates, so what its own one says about that doesn't matter */
        { "a CA that may not sign", L"localhost", szOID_PKIX_KP_SERVER_AUTH, FALSE,
          {{ 0, FLAG_CA, ERROR_WINHTTP_SECURE_INVALID_CA }},
          TRUE, CERT_DIGITAL_SIGNATURE_KEY_USAGE | CERT_KEY_ENCIPHERMENT_KEY_USAGE },
        { "no CA that may sign", L"localhost", szOID_PKIX_KP_SERVER_AUTH, FALSE,
          {{ 0, FLAG_CA, ERROR_WINHTTP_SECURE_INVALID_CA }},
          FALSE, CERT_DIGITAL_SIGNATURE_KEY_USAGE | CERT_KEY_ENCIPHERMENT_KEY_USAGE | CERT_KEY_CERT_SIGN_KEY_USAGE },
        { "unknown critical extension", L"localhost", szOID_PKIX_KP_CLIENT_AUTH, FALSE,
          {{ 0, FLAG_CA | FLAG_USAGE | FLAG_INVALID, ERROR_WINHTTP_SECURE_CERT_WRONG_USAGE },
           { IGNORE_USAGE, FLAG_CA | FLAG_INVALID, ERROR_WINHTTP_SECURE_INVALID_CERT },
           { IGNORE_ALL, FLAG_INVALID, ERROR_WINHTTP_SECURE_INVALID_CERT }}, FALSE, 0, TRUE },
    };
    const CERT_CONTEXT *cert;
    struct server server;
    unsigned int i, j;
    HANDLE thread;

    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        winetest_push_context( "%s", tests[i].test );
        if ((cert = create_certificate( tests[i].name, tests[i].usage, tests[i].expired, tests[i].ca,
                                        tests[i].key_usage, tests[i].unknown )))
        {
            if ((thread = start_server( &server, MODE_TLS, cert )))
            {
                for (j = 0; j < ARRAY_SIZE(tests[i].requests) && tests[i].requests[j].failure; j++)
                {
                    DWORD ignore = tests[i].requests[j].ignore, failure = tests[i].requests[j].failure;

                    send_request( server.port, ignore, FALSE, failure, ERROR_WINHTTP_SECURE_FAILURE );
                    send_request( server.port, ignore, TRUE, failure, ERROR_WINHTTP_SECURE_FAILURE );
                    send_IWinHttpRequest( server.port, ignore, tests[i].requests[j].object_error );
                }
                if (!(tests[i].requests[0].failure & FLAG_USAGE))
                {
                    send_request( server.port, IGNORE_CA | IGNORE_NAME | IGNORE_DATE, FALSE, 0, 0 );
                    /* the server closes the connection after the handshake */
                    send_IWinHttpRequest( server.port, IGNORE_CA | IGNORE_NAME | IGNORE_DATE, ERROR_WINHTTP_INVALID_SERVER_RESPONSE );
                }
                if (!tests[i].unknown)
                {
                    send_request( server.port, IGNORE_ALL, FALSE, 0, 0 );
                    send_request( server.port, IGNORE_ALL, TRUE, 0, 0 );
                }
                stop_server( &server, thread );
            }
            CertFreeCertificateContext( cert );
        }
        winetest_pop_context();
    }
}

/* the same certificate, from an issuer that the server doesn't send */
static const CERT_CONTEXT *create_issued_certificate( const CERT_CONTEXT *cert )
{
    CRYPT_KEY_PROV_INFO key = { container, (WCHAR *)MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, 0, 0, NULL, AT_KEYEXCHANGE };
    CERT_INFO info = *cert->pCertInfo;
    BYTE issuer[128], encoded[2048];
    const CERT_CONTEXT *issued;
    HCRYPTPROV prov;
    DWORD size;
    BOOL ret;

    info.Issuer.pbData = issuer;
    info.Issuer.cbData = sizeof(issuer);
    ret = CertStrToNameW( X509_ASN_ENCODING, L"CN=winetest issuer", CERT_X500_NAME_STR, NULL, issuer, &info.Issuer.cbData, NULL );
    ok( ret, "got %#lx\n", GetLastError() );
    ret = CryptAcquireContextW( &prov, container, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, 0 );
    ok( ret, "got %#lx\n", GetLastError() );
    size = sizeof(encoded);
    ret = CryptSignAndEncodeCertificate( prov, AT_KEYEXCHANGE, X509_ASN_ENCODING, X509_CERT_TO_BE_SIGNED, &info,
                                         &info.SignatureAlgorithm, NULL, encoded, &size );
    ok( ret, "got %#lx\n", GetLastError() );
    issued = CertCreateCertificateContext( X509_ASN_ENCODING, encoded, size );
    ok( issued != NULL, "got %#lx\n", GetLastError() );
    ret = CertSetCertificateContextProperty( issued, CERT_KEY_PROV_INFO_PROP_ID, 0, &key );
    ok( ret, "got %#lx\n", GetLastError() );
    CryptReleaseContext( prov, 0 );
    return issued;
}

/* When the program wants to know whether the certificate is revoked, an answer is needed, also from an issuer that it ignores. */
static void test_revocation(void)
{
    const CERT_CONTEXT *cert, *issued;
    struct server server;
    HANDLE thread;

    if (!(cert = create_certificate( L"localhost", szOID_PKIX_KP_SERVER_AUTH, FALSE, FALSE, 0, FALSE ))) return;
    issued = create_issued_certificate( cert );

    if ((thread = start_server( &server, MODE_TLS, issued )))
    {
        send_request( server.port, 0, FALSE, FLAG_CA, ERROR_WINHTTP_SECURE_FAILURE );
        send_request( server.port, IGNORE_CA, FALSE, 0, 0 );
        check_revocation = TRUE;
        send_request( server.port, 0, FALSE, FLAG_CA | FLAG_REVOCATION, ERROR_WINHTTP_SECURE_FAILURE );
        send_request( server.port, IGNORE_CA, FALSE, FLAG_REVOCATION, ERROR_WINHTTP_SECURE_FAILURE );
        send_request( server.port, IGNORE_ALL, TRUE, FLAG_REVOCATION, ERROR_WINHTTP_SECURE_FAILURE );
        check_revocation = FALSE;
        stop_server( &server, thread );
    }
    /* there is nobody who could revoke this one */
    if ((thread = start_server( &server, MODE_TLS, cert )))
    {
        check_revocation = TRUE;
        send_request( server.port, 0, FALSE, FLAG_CA, ERROR_WINHTTP_SECURE_FAILURE );
        send_request( server.port, IGNORE_CA, FALSE, 0, 0 );
        check_revocation = FALSE;
        stop_server( &server, thread );
    }
    CertFreeCertificateContext( issued );
    CertFreeCertificateContext( cert );
}

enum client { UNSET, NONE, ANN, BOB };
static const CERT_CONTEXT *client_certs[BOB + 1];

static DWORD get_answer( HINTERNET ses, WORD port, DWORD ignore, BOOL revocation, enum client client )
{
    DWORD err = 0, feature = WINHTTP_ENABLE_SSL_REVOCATION, size;
    HINTERNET con, req;
    char buf[16];
    BOOL ret;

    con = WinHttpConnect( ses, L"localhost", port, 0 );
    ok( con != NULL, "got %lu\n", GetLastError() );
    req = WinHttpOpenRequest( con, NULL, L"/", NULL, NULL, NULL, WINHTTP_FLAG_SECURE );
    ok( req != NULL, "got %lu\n", GetLastError() );
    ret = WinHttpSetOption( req, WINHTTP_OPTION_SECURITY_FLAGS, &ignore, sizeof(ignore) );
    ok( ret, "got %lu\n", GetLastError() );
    if (revocation)
    {
        ret = WinHttpSetOption( req, WINHTTP_OPTION_ENABLE_FEATURE, &feature, sizeof(feature) );
        ok( ret, "got %lu\n", GetLastError() );
    }
    if (client != UNSET)
    {
        /* null for none */
        ret = WinHttpSetOption( req, WINHTTP_OPTION_CLIENT_CERT_CONTEXT, (void *)client_certs[client],
                                client == NONE ? 0 : sizeof(CERT_CONTEXT) );
        ok( ret, "got %lu\n", GetLastError() );
    }
    if (!WinHttpSendRequest( req, NULL, 0, NULL, 0, 0, 0 ) || !WinHttpReceiveResponse( req, NULL )) err = GetLastError();
    /* to the end, so that the connection can be used again */
    else while (WinHttpReadData( req, buf, sizeof(buf), &size ) && size) {}
    WinHttpCloseHandle( req );
    WinHttpCloseHandle( con );
    return err;
}

/* what a request may do with the connection of another one */
static void test_kept_connections(void)
{
    static const struct
    {
        const char *test;
        BOOL two_sessions;
        struct { DWORD ignore; BOOL revocation; DWORD protocols; enum client client; } first, second;
        DWORD error;
        LONG handshakes; /* 0 when it doesn't matter */
    }
    tests[] =
    {
        /* what a session has seen it trusts */
        { "same", FALSE, { IGNORE_ALL }, { IGNORE_ALL }, 0, 1 },
        { "strict", FALSE, { IGNORE_ALL }, { 0 }, 0, 1 },
        { "revocation", FALSE, { IGNORE_ALL }, { IGNORE_ALL, TRUE }, 0, 1 },
        { "protocols", FALSE, { IGNORE_ALL, FALSE, WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 },
          { IGNORE_ALL, FALSE, WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_1 }, ERROR_WINHTTP_CANNOT_CONNECT },
        /* but not what another one has seen */
        { "same", TRUE, { IGNORE_ALL }, { IGNORE_ALL }, 0, 1 },
        { "strict", TRUE, { IGNORE_ALL }, { 0 }, ERROR_WINHTTP_SECURE_FAILURE },
        { "enough", TRUE, { IGNORE_ALL }, { IGNORE_CA }, 0 },
        { "not enough", TRUE, { IGNORE_ALL }, { IGNORE_NAME }, ERROR_WINHTTP_SECURE_FAILURE },
        { "revocation", TRUE, { IGNORE_ALL }, { IGNORE_ALL, TRUE }, ERROR_WINHTTP_SECURE_FAILURE },
        { "protocols", TRUE, { IGNORE_ALL, FALSE, WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 },
          { IGNORE_ALL, FALSE, WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_1 }, ERROR_WINHTTP_CANNOT_CONNECT },
        /* Who has set nothing gets any connection of the session. The server doesn't even have to ask for a certificate. */
        { "certificate, unset", FALSE, { IGNORE_ALL, FALSE, 0, ANN }, { IGNORE_ALL }, 0, 1 },
        { "certificate, none", FALSE, { IGNORE_ALL, FALSE, 0, ANN }, { IGNORE_ALL, FALSE, 0, NONE }, 0, 2 },
        { "certificate, same", FALSE, { IGNORE_ALL, FALSE, 0, ANN }, { IGNORE_ALL, FALSE, 0, ANN }, 0, 1 },
        { "certificate, another", FALSE, { IGNORE_ALL, FALSE, 0, ANN }, { IGNORE_ALL, FALSE, 0, BOB }, 0, 2 },
        { "unset, certificate", FALSE, { IGNORE_ALL }, { IGNORE_ALL, FALSE, 0, ANN }, 0, 2 },
        { "unset, none", FALSE, { IGNORE_ALL }, { IGNORE_ALL, FALSE, 0, NONE }, 0, 1 },
        { "certificate, unset", TRUE, { IGNORE_ALL, FALSE, 0, ANN }, { IGNORE_ALL }, 0, 2 },
        { "certificate, none", TRUE, { IGNORE_ALL, FALSE, 0, ANN }, { IGNORE_ALL, FALSE, 0, NONE }, 0, 2 },
        { "certificate, same", TRUE, { IGNORE_ALL, FALSE, 0, ANN }, { IGNORE_ALL, FALSE, 0, ANN }, 0, 2 },
        { "unset, certificate", TRUE, { IGNORE_ALL }, { IGNORE_ALL, FALSE, 0, ANN }, 0, 2 },
        { "unset, none", TRUE, { IGNORE_ALL }, { IGNORE_ALL, FALSE, 0, NONE }, 0, 1 },
    };
    const CERT_CONTEXT *cert, *issued;
    struct server server;
    HINTERNET ses, ses2;
    unsigned int i;
    HANDLE thread;
    DWORD err;
    BOOL ret;

    if (!(cert = create_certificate( L"localhost", szOID_PKIX_KP_SERVER_AUTH, FALSE, FALSE, 0, FALSE ))) return;
    issued = create_issued_certificate( cert );
    client_certs[ANN] = create_certificate( L"ann", szOID_PKIX_KP_CLIENT_AUTH, FALSE, FALSE, 0, FALSE );
    client_certs[BOB] = create_certificate( L"bob", szOID_PKIX_KP_CLIENT_AUTH, FALSE, FALSE, 0, FALSE );
    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        /* a new port each time, without connections */
        if (!(thread = start_server( &server, MODE_KEEP, issued ))) break;
        winetest_push_context( "%s, %s", tests[i].two_sessions ? "two sessions" : "one session", tests[i].test );
        ses = WinHttpOpen( L"winetest", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0 );
        ok( ses != NULL, "got %lu\n", GetLastError() );
        ses2 = tests[i].two_sessions ? WinHttpOpen( L"winetest", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0 ) : ses;
        ok( ses2 != NULL, "got %lu\n", GetLastError() );

        if (tests[i].first.protocols)
        {
            ret = WinHttpSetOption( ses, WINHTTP_OPTION_SECURE_PROTOCOLS, (void *)&tests[i].first.protocols, sizeof(DWORD) );
            ok( ret, "got %lu\n", GetLastError() );
        }
        err = get_answer( ses, server.port, tests[i].first.ignore, tests[i].first.revocation, tests[i].first.client );
        ok( !err, "got error %lu\n", err );
        if (tests[i].second.protocols)
        {
            ret = WinHttpSetOption( ses2, WINHTTP_OPTION_SECURE_PROTOCOLS, (void *)&tests[i].second.protocols, sizeof(DWORD) );
            ok( ret, "got %lu\n", GetLastError() );
        }
        server_may_fail = !!tests[i].second.protocols;
        err = get_answer( ses2, server.port, tests[i].second.ignore, tests[i].second.revocation, tests[i].second.client );
        ok( err == tests[i].error, "got error %lu, expected %lu\n", err, tests[i].error );
        if (tests[i].handshakes) ok( server.handshakes == tests[i].handshakes, "got %ld handshakes\n", server.handshakes );

        if (ses2 != ses) WinHttpCloseHandle( ses2 );
        WinHttpCloseHandle( ses );
        stop_server( &server, thread );
        server_may_fail = FALSE;
        winetest_pop_context();
    }
    CertFreeCertificateContext( client_certs[ANN] );
    CertFreeCertificateContext( client_certs[BOB] );
    CertFreeCertificateContext( issued );
    CertFreeCertificateContext( cert );
}

static void test_failed_handshake(void)
{
    struct server server;
    HANDLE thread;

    if ((thread = start_server( &server, MODE_PLAIN, NULL )))
    {
        winetest_push_context( "no TLS" );
        send_request( server.port, 0, FALSE, FLAG_CHANNEL, ERROR_WINHTTP_SECURE_FAILURE );
        send_request( server.port, IGNORE_ALL, TRUE, FLAG_CHANNEL, ERROR_WINHTTP_SECURE_FAILURE );
        send_IWinHttpRequest( server.port, 0, ERROR_WINHTTP_SECURE_CHANNEL_ERROR );
        stop_server( &server, thread );
        winetest_pop_context();
    }
    if ((thread = start_server( &server, MODE_CLOSE, NULL )))
    {
        winetest_push_context( "closed" );
        send_request( server.port, 0, FALSE, 0, ERROR_WINHTTP_CANNOT_CONNECT );
        send_request( server.port, 0, TRUE, 0, ERROR_WINHTTP_CANNOT_CONNECT );
        send_IWinHttpRequest( server.port, 0, ERROR_WINHTTP_CANNOT_CONNECT );
        stop_server( &server, thread );
        winetest_pop_context();
    }
    if ((thread = start_server( &server, MODE_RESET, NULL )))
    {
        winetest_push_context( "reset" );
        send_request( server.port, 0, FALSE, 0, ERROR_WINHTTP_CONNECTION_ERROR );
        send_request( server.port, 0, TRUE, 0, ERROR_WINHTTP_CONNECTION_ERROR );
        send_IWinHttpRequest( server.port, 0, ERROR_WINHTTP_CONNECTION_ERROR );
        stop_server( &server, thread );
        winetest_pop_context();
    }
}

START_TEST(certificate)
{
    HCRYPTPROV prov;
    WSADATA data;

    WSAStartup( MAKEWORD( 2, 2 ), &data );
    CoInitialize( NULL );
    swprintf( container, ARRAY_SIZE(container), L"winetest-winhttp-%lu", GetCurrentProcessId() );

    test_refused_certificates();
    test_revocation();
    test_kept_connections();
    test_failed_handshake();

    CryptAcquireContextW( &prov, container, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_DELETEKEYSET );
    CoUninitialize();
    WSACleanup();
}
