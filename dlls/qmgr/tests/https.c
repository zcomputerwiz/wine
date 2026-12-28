/*
 * Tests for the security flags of a job: certificates and redirects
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
#include <stdio.h>
#include <windef.h>
#include <winbase.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <winerror.h>
#include <wincrypt.h>
#include <sspi.h>
#include <schannel.h>
#include <bits.h>
#include <bits2_5.h>
#include <bits5_0.h>

#include "wine/test.h"

/* errors of WinHTTP, whose header doesn't go together with others */
#define E_CA            __HRESULT_FROM_WIN32( 12045 )
#define E_NAME          __HRESULT_FROM_WIN32( 12038 )
#define E_DATE          __HRESULT_FROM_WIN32( 12037 )
#define E_UNKNOWN       __HRESULT_FROM_WIN32( 12057 ) /* whether the certificate is revoked */
#define E_REDIRECTS     __HRESULT_FROM_WIN32( 12156 )
#define E_STATUS(x)     MAKE_HRESULT( SEVERITY_ERROR, FACILITY_HTTP, x )

#define CHECK           BG_SSL_ENABLE_CRL_CHECK
#define IGNORE_NAME     BG_SSL_IGNORE_CERT_CN_INVALID
#define IGNORE_DATE     BG_SSL_IGNORE_CERT_DATE_INVALID
#define IGNORE_CA       BG_SSL_IGNORE_UNKNOWN_CA
#define IGNORE_USAGE    BG_SSL_IGNORE_CERT_WRONG_USAGE
#define IGNORE_ALL      (IGNORE_NAME | IGNORE_DATE | IGNORE_CA | IGNORE_USAGE)
#define REPORT          BG_HTTP_REDIRECT_POLICY_ALLOW_REPORT
#define DISALLOW        BG_HTTP_REDIRECT_POLICY_DISALLOW
#define TO_HTTP         BG_HTTP_REDIRECT_POLICY_ALLOW_HTTPS_TO_HTTP

struct server
{
    SOCKET s;
    BOOL tls;
    CredHandle cred;
    HANDLE thread;
    WCHAR url[40];
};

static const char content[] = "the file of the server";
static IBackgroundCopyManager *manager;
static WCHAR container[64], target[MAX_PATH];
static struct server http_server, https_server;
static LONG keep_requests;

/* A certificate for the server, signed by itself or by an issuer that nobody knows. The key is always the same. */
static const CERT_CONTEXT *create_certificate( HCRYPTPROV prov, const WCHAR *name, const char *usage, BOOL expired,
                                               const CERT_CONTEXT *issuer )
{
    static const WCHAR provider[] = MS_ENH_RSA_AES_PROV_W;
    CRYPT_KEY_PROV_INFO key = { container, (WCHAR *)provider, PROV_RSA_AES, 0, 0, NULL, AT_KEYEXCHANGE };
    CERT_ALT_NAME_ENTRY alt_name = { CERT_ALT_NAME_DNS_NAME };
    CERT_ALT_NAME_INFO alt_names = { 1, &alt_name };
    CERT_ENHKEY_USAGE usages = { 1, (char **)&usage };
    CERT_BASIC_CONSTRAINTS2_INFO constraints = { TRUE };
    BYTE subject[128], alt_buf[128], usage_buf[64], constraints_buf[16], key_buf[512], encoded[2048], serial[8];
    CERT_PUBLIC_KEY_INFO *public_key = (CERT_PUBLIC_KEY_INFO *)key_buf;
    CERT_EXTENSION ext[2];
    CERT_INFO info = { CERT_V3 };
    const CERT_CONTEXT *cert;
    WCHAR subject_str[64];
    ULARGE_INTEGER time;
    DWORD size;
    BOOL ret;

    info.rgExtension = ext;
    if (usage)
    {
        alt_name.pwszDNSName = (WCHAR *)name;
        size = sizeof(alt_buf);
        ret = CryptEncodeObjectEx( X509_ASN_ENCODING, X509_ALTERNATE_NAME, &alt_names, 0, NULL, alt_buf, &size );
        ok( ret, "got %#lx\n", GetLastError() );
        ext[0].pszObjId = (char *)szOID_SUBJECT_ALT_NAME2;
        ext[0].fCritical = FALSE;
        ext[0].Value.pbData = alt_buf;
        ext[0].Value.cbData = size;
        size = sizeof(usage_buf);
        ret = CryptEncodeObjectEx( X509_ASN_ENCODING, X509_ENHANCED_KEY_USAGE, &usages, 0, NULL, usage_buf, &size );
        ok( ret, "got %#lx\n", GetLastError() );
        ext[1].pszObjId = (char *)szOID_ENHANCED_KEY_USAGE;
        ext[1].fCritical = FALSE;
        ext[1].Value.pbData = usage_buf;
        ext[1].Value.cbData = size;
        info.cExtension = 2;
    }
    else
    {
        size = sizeof(constraints_buf);
        ret = CryptEncodeObjectEx( X509_ASN_ENCODING, X509_BASIC_CONSTRAINTS2, &constraints, 0, NULL, constraints_buf, &size );
        ok( ret, "got %#lx\n", GetLastError() );
        ext[0].pszObjId = (char *)szOID_BASIC_CONSTRAINTS2;
        ext[0].fCritical = TRUE;
        ext[0].Value.pbData = constraints_buf;
        ext[0].Value.cbData = size;
        info.cExtension = 1;
    }

    swprintf( subject_str, ARRAY_SIZE(subject_str), L"CN=%s", name );
    info.Subject.cbData = sizeof(subject);
    info.Subject.pbData = subject;
    ret = CertStrToNameW( X509_ASN_ENCODING, subject_str, CERT_X500_NAME_STR, NULL, subject, &info.Subject.cbData, NULL );
    ok( ret, "got %#lx\n", GetLastError() );
    info.Issuer = issuer ? issuer->pCertInfo->Subject : info.Subject;

    CryptGenRandom( prov, sizeof(serial), serial );
    serial[sizeof(serial) - 1] = 1;
    info.SerialNumber.cbData = sizeof(serial);
    info.SerialNumber.pbData = serial;
    info.SignatureAlgorithm.pszObjId = (char *)szOID_RSA_SHA256RSA;
    GetSystemTimeAsFileTime( (FILETIME *)&time );
    time.QuadPart -= 100 * (ULONGLONG)864000000000;
    info.NotBefore = *(FILETIME *)&time;
    time.QuadPart += (expired ? 50 : 300) * (ULONGLONG)864000000000;
    info.NotAfter = *(FILETIME *)&time;
    size = sizeof(key_buf);
    ret = CryptExportPublicKeyInfo( prov, AT_KEYEXCHANGE, X509_ASN_ENCODING, public_key, &size );
    ok( ret, "got %#lx\n", GetLastError() );
    info.SubjectPublicKeyInfo = *public_key;

    size = sizeof(encoded);
    ret = CryptSignAndEncodeCertificate( prov, AT_KEYEXCHANGE, X509_ASN_ENCODING, X509_CERT_TO_BE_SIGNED, &info,
                                         &info.SignatureAlgorithm, NULL, encoded, &size );
    ok( ret, "got %#lx\n", GetLastError() );
    cert = CertCreateCertificateContext( X509_ASN_ENCODING, encoded, size );
    ok( cert != NULL, "got %#lx\n", GetLastError() );
    ret = CertSetCertificateContextProperty( cert, CERT_KEY_PROV_INFO_PROP_ID, 0, &key );
    ok( ret, "got %#lx\n", GetLastError() );
    if (issuer)
    {
        /* the server sends what is in the store of the certificate */
        HCERTSTORE store = CertOpenStore( CERT_STORE_PROV_MEMORY, 0, 0, CERT_STORE_CREATE_NEW_FLAG, NULL );
        const CERT_CONTEXT *copy = NULL;

        CertAddCertificateContextToStore( store, issuer, CERT_STORE_ADD_ALWAYS, NULL );
        CertAddCertificateContextToStore( store, cert, CERT_STORE_ADD_ALWAYS, &copy );
        ok( copy != NULL, "got %#lx\n", GetLastError() );
        CertFreeCertificateContext( cert );
        cert = copy;
        CertCloseStore( store, 0 );
    }
    return cert;
}

/* Returns FALSE when the client has gone, which it does when it refuses the certificate. */
static BOOL server_handshake( struct server *server, SOCKET s, CtxtHandle *ctx )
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
            if ((ret = recv( s, (char *)buf + len, sizeof(buf) - len, 0 )) <= 0) break;
            len += ret;
        }
        memset( in, 0, sizeof(in) );
        in[0].BufferType = SECBUFFER_TOKEN;
        in[0].pvBuffer = buf;
        in[0].cbBuffer = len;
        memset( &out, 0, sizeof(out) );
        out.BufferType = SECBUFFER_TOKEN;
        status = AcceptSecurityContext( &server->cred, have_ctx ? ctx : NULL, &in_desc,
                                        ASC_REQ_ALLOCATE_MEMORY | ASC_REQ_STREAM | ASC_REQ_CONFIDENTIALITY,
                                        0, ctx, &out_desc, &attrs, NULL );
        if (status == SEC_E_INCOMPLETE_MESSAGE) continue;
        if (status == SEC_E_OK || status == SEC_I_CONTINUE_NEEDED) have_ctx = TRUE;
        if (out.cbBuffer && out.pvBuffer)
        {
            send( s, out.pvBuffer, out.cbBuffer, 0 );
            FreeContextBuffer( out.pvBuffer );
        }
        if (in[1].BufferType == SECBUFFER_EXTRA)
        {
            memmove( buf, buf + len - in[1].cbBuffer, in[1].cbBuffer );
            len = in[1].cbBuffer;
        }
        else len = 0;
    }
    if (status != SEC_E_OK && have_ctx) DeleteSecurityContext( ctx );
    return status == SEC_E_OK;
}

/* the request, with an end */
static BOOL receive_request( SOCKET s, CtxtHandle *ctx, char *request, DWORD size )
{
    SecBuffer bufs[4];
    SecBufferDesc desc = { SECBUFFER_VERSION, 4, bufs };
    SECURITY_STATUS status;
    DWORD len = 0;
    int ret;

    while (len < size - 1 && (ret = recv( s, request + len, size - 1 - len, 0 )) > 0)
    {
        len += ret;
        request[len] = 0;
        if (ctx)
        {
            /* the clients send it in one record */
            memset( bufs, 0, sizeof(bufs) );
            bufs[0].BufferType = SECBUFFER_DATA;
            bufs[0].pvBuffer = request;
            bufs[0].cbBuffer = len;
            status = DecryptMessage( ctx, &desc, 0, NULL );
            if (status == SEC_E_INCOMPLETE_MESSAGE) continue;
            if (status != SEC_E_OK || bufs[1].BufferType != SECBUFFER_DATA) return FALSE;
            memmove( request, bufs[1].pvBuffer, bufs[1].cbBuffer );
            request[bufs[1].cbBuffer] = 0;
            return strstr( request, "\r\n\r\n" ) != NULL;
        }
        if (strstr( request, "\r\n\r\n" )) return TRUE;
    }
    return FALSE;
}

static void send_data( SOCKET s, CtxtHandle *ctx, const char *data )
{
    SecPkgContext_StreamSizes sizes;
    SecBuffer bufs[4];
    SecBufferDesc desc = { SECBUFFER_VERSION, 4, bufs };
    DWORD len = strlen( data );
    SECURITY_STATUS status;
    char buf[2048];

    if (!ctx)
    {
        send( s, data, len, 0 );
        return;
    }
    status = QueryContextAttributesW( ctx, SECPKG_ATTR_STREAM_SIZES, &sizes );
    ok( status == SEC_E_OK, "got %#lx\n", status );
    memset( bufs, 0, sizeof(bufs) );
    bufs[0].BufferType = SECBUFFER_STREAM_HEADER;
    bufs[0].pvBuffer = buf;
    bufs[0].cbBuffer = sizes.cbHeader;
    bufs[1].BufferType = SECBUFFER_DATA;
    bufs[1].pvBuffer = buf + sizes.cbHeader;
    bufs[1].cbBuffer = len;
    bufs[2].BufferType = SECBUFFER_STREAM_TRAILER;
    bufs[2].pvBuffer = buf + sizes.cbHeader + len;
    bufs[2].cbBuffer = sizes.cbTrailer;
    memcpy( bufs[1].pvBuffer, data, len );
    status = EncryptMessage( ctx, 0, &desc, 0 );
    ok( status == SEC_E_OK, "got %#lx\n", status );
    send( s, buf, bufs[0].cbBuffer + bufs[1].cbBuffer + bufs[2].cbBuffer, 0 );
}

/* whether there can be another request */
static BOOL send_answer( struct server *server, SOCKET s, CtxtHandle *ctx, const char *request )
{
    BOOL keep = FALSE;
    const char *path = strchr( request, '/' );
    char answer[512], location[64] = "";
    int status = 302;

    if (!path) return FALSE;
    if (!strncmp( path, "/http ", 6 )) sprintf( location, "%lsfile", http_server.url );
    else if (!strncmp( path, "/https ", 7 )) sprintf( location, "%lsfile", https_server.url );
    else if (!strncmp( path, "/relative ", 10 )) strcpy( location, "/file" );
    else if (!strncmp( path, "/moved ", 7 ))
    {
        strcpy( location, "/file" );
        status = 301;
    }
    else if (!strncmp( path, "/again ", 7 )) strcpy( location, "/again" );
    else if (!strncmp( path, "/missing ", 9 )) strcpy( location, "/nothing" );

    if (location[0]) sprintf( answer, "HTTP/1.1 %d Moved\r\nConnection: close\r\nContent-Length: 0\r\nLocation: %s\r\n\r\n",
                              status, location );
    else if (!strncmp( path, "/nothing ", 9 ))
        strcpy( answer, "HTTP/1.1 404 Nothing\r\nConnection: close\r\nContent-Length: 0\r\n\r\n" );
    else
    {
        if ((keep = !strncmp( path, "/keep ", 6 ))) InterlockedIncrement( &keep_requests );
        sprintf( answer, "HTTP/1.1 200 OK\r\n%sContent-Length: %d\r\n\r\n%s", keep ? "" : "Connection: close\r\n",
                 (int)strlen( content ), strncmp( request, "HEAD ", 5 ) ? content : "" );
    }
    send_data( s, ctx, answer );
    return keep;
}

struct connection
{
    struct server *server;
    SOCKET s;
};

static DWORD CALLBACK connection_thread( void *arg )
{
    struct connection *conn = arg;
    struct server *server = conn->server;
    DWORD timeout = 10000;
    SOCKET s = conn->s;
    char request[8192];
    CtxtHandle ctx;

    free( conn );
    setsockopt( s, SOL_SOCKET, SO_RCVTIMEO, (char *)&timeout, sizeof(timeout) );
    if (!server->tls)
    {
        if (receive_request( s, NULL, request, sizeof(request) )) send_answer( server, s, NULL, request );
    }
    else if (server_handshake( server, s, &ctx ))
    {
        while (receive_request( s, &ctx, request, sizeof(request) ) && send_answer( server, s, &ctx, request )) /* nothing */;
        DeleteSecurityContext( &ctx );
    }
    shutdown( s, SD_SEND );
    while (recv( s, request, sizeof(request), 0 ) > 0) /* nothing */;
    closesocket( s );
    return 0;
}

static DWORD CALLBACK server_thread( void *arg )
{
    HANDLE threads[MAXIMUM_WAIT_OBJECTS];
    struct server *server = arg;
    struct connection *conn;
    DWORD count = 0, i;
    SOCKET s;

    while ((s = accept( server->s, NULL, NULL )) != INVALID_SOCKET)
    {
        if (count == ARRAY_SIZE(threads))
        {
            i = WaitForMultipleObjects( count, threads, FALSE, INFINITE ) - WAIT_OBJECT_0;
            CloseHandle( threads[i] );
            threads[i] = threads[--count];
        }
        conn = malloc( sizeof(*conn) );
        conn->server = server;
        conn->s = s;
        threads[count++] = CreateThread( NULL, 0, connection_thread, conn, 0, NULL );
    }
    WaitForMultipleObjects( count, threads, TRUE, 20000 );
    for (i = 0; i < count; i++) CloseHandle( threads[i] );
    return 0;
}

static BOOL start_server( struct server *server, const CERT_CONTEXT *cert )
{
    SCHANNEL_CRED cred = { SCHANNEL_CRED_VERSION };
    struct sockaddr_in6 addr = { AF_INET6 };
    int off = 0, len = sizeof(addr), ret;
    SECURITY_STATUS status;

    server->tls = cert != NULL;
    if (cert)
    {
        cred.cCreds = 1;
        cred.paCred = &cert;
        cred.grbitEnabledProtocols = SP_PROT_TLS1_2_SERVER;
        cred.dwFlags = SCH_CRED_NO_SYSTEM_MAPPER;
        status = AcquireCredentialsHandleW( NULL, (WCHAR *)UNISP_NAME_W, SECPKG_CRED_INBOUND, NULL, &cred, NULL, NULL,
                                            &server->cred, NULL );
        ok( status == SEC_E_OK, "got %#lx\n", status );
        if (status != SEC_E_OK) return FALSE;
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
        if (cert) FreeCredentialsHandle( &server->cred );
        return FALSE;
    }
    swprintf( server->url, ARRAY_SIZE(server->url), L"%s://localhost:%u/", cert ? L"https" : L"http", ntohs( addr.sin6_port ) );
    server->thread = CreateThread( NULL, 0, server_thread, server, 0, NULL );
    return TRUE;
}

static void stop_server( struct server *server )
{
    closesocket( server->s );
    ok( !WaitForSingleObject( server->thread, 30000 ), "the server doesn't end\n" );
    CloseHandle( server->thread );
    if (server->tls) FreeCredentialsHandle( &server->cred );
}

static IBackgroundCopyJob *create_job( const WCHAR *url, IBackgroundCopyJobHttpOptions **options )
{
    BITS_JOB_PROPERTY_VALUE value;
    IBackgroundCopyJob5 *job5;
    IBackgroundCopyJob *job;
    HRESULT hr;
    GUID id;

    hr = IBackgroundCopyManager_CreateJob( manager, L"winetest https", BG_JOB_TYPE_DOWNLOAD, &id, &job );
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
    hr = IBackgroundCopyJob_QueryInterface( job, &IID_IBackgroundCopyJobHttpOptions, (void **)options );
    ok( hr == S_OK, "got %#lx\n", hr );
    return job;
}

/* A job with these flags; S_OK for one that transfers the file. */
static void test_job( const struct server *server, const char *path, ULONG flags, HRESULT expect, BOOL transient,
                      const WCHAR *expect_name )
{
    BG_JOB_STATE state = BG_JOB_STATE_QUEUED, expect_state;
    IBackgroundCopyJobHttpOptions *options;
    BG_ERROR_CONTEXT context = 0;
    IEnumBackgroundCopyFiles *files;
    IBackgroundCopyError *error;
    DWORD start, size = 0;
    IBackgroundCopyFile *file;
    IBackgroundCopyJob *job;
    HRESULT hr, code = S_OK;
    WCHAR url[64], *name;
    HANDLE handle;
    char buf[64];

    winetest_push_context( "%ls%s, flags %#lx", server->url, path, flags );
    swprintf( url, ARRAY_SIZE(url), L"%s%S", server->url, path );
    if (!(job = create_job( url, &options )))
    {
        winetest_pop_context();
        return;
    }
    hr = IBackgroundCopyJobHttpOptions_SetSecurityFlags( options, flags );
    ok( hr == S_OK, "got %#lx\n", hr );
    IBackgroundCopyJobHttpOptions_Release( options );
    hr = IBackgroundCopyJob_Resume( job );
    ok( hr == S_OK, "got %#lx\n", hr );

    for (start = GetTickCount(); GetTickCount() - start < 60000; Sleep( 20 ))
    {
        IBackgroundCopyJob_GetState( job, &state );
        if (state == BG_JOB_STATE_TRANSFERRED || state == BG_JOB_STATE_ERROR || state == BG_JOB_STATE_TRANSIENT_ERROR) break;
    }
    expect_state = !expect ? BG_JOB_STATE_TRANSFERRED : transient ? BG_JOB_STATE_TRANSIENT_ERROR : BG_JOB_STATE_ERROR;
    ok( state == expect_state, "got state %d, expected %d\n", state, expect_state );
    hr = IBackgroundCopyJob_GetError( job, &error );
    ok( hr == (expect ? S_OK : BG_E_ERROR_INFORMATION_UNAVAILABLE), "got %#lx\n", hr );
    if (hr == S_OK)
    {
        IBackgroundCopyError_GetError( error, &context, &code );
        ok( code == expect, "got error %#lx, expected %#lx\n", code, expect );
        ok( context == BG_ERROR_CONTEXT_REMOTE_FILE, "got context %d\n", context );
        IBackgroundCopyError_Release( error );
    }

    hr = IBackgroundCopyJob_EnumFiles( job, &files );
    ok( hr == S_OK, "got %#lx\n", hr );
    hr = IEnumBackgroundCopyFiles_Next( files, 1, &file, NULL );
    ok( hr == S_OK, "got %#lx\n", hr );
    hr = IBackgroundCopyFile_GetRemoteName( file, &name );
    ok( hr == S_OK, "got %#lx\n", hr );
    if (!expect_name) expect_name = url;
    /* Windows notes an address with http: that it refused to follow, and goes there the next time */
    ok( !wcscmp( name, expect_name ) || broken( expect == E_STATUS(302) && !(flags & DISALLOW) && (flags & REPORT) ),
        "got %s, expected %s\n", debugstr_w(name), debugstr_w(expect_name) );
    CoTaskMemFree( name );
    IBackgroundCopyFile_Release( file );
    IEnumBackgroundCopyFiles_Release( files );

    if (state == BG_JOB_STATE_TRANSFERRED)
    {
        hr = IBackgroundCopyJob_Complete( job );
        ok( hr == S_OK, "got %#lx\n", hr );
        handle = CreateFileW( target, GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL );
        ok( handle != INVALID_HANDLE_VALUE, "got error %lu\n", GetLastError() );
        ReadFile( handle, buf, sizeof(buf) - 1, &size, NULL );
        buf[size] = 0;
        ok( !strcmp( buf, content ), "got %s\n", debugstr_a(buf) );
        CloseHandle( handle );
        DeleteFileW( target );
    }
    else IBackgroundCopyJob_Cancel( job );
    IBackgroundCopyJob_Release( job );
    winetest_pop_context();
}

static void test_flags(void)
{
    static const ULONG good[] =
    {
        CHECK, IGNORE_NAME, IGNORE_DATE, IGNORE_CA, IGNORE_USAGE, IGNORE_ALL | CHECK, REPORT, DISALLOW, TO_HTTP,
        REPORT | TO_HTTP, DISALLOW | TO_HTTP, IGNORE_ALL | CHECK | REPORT | TO_HTTP, 0
    };
    static const ULONG bad[] = { 0x20, 0x40, 0x80, 0x400, 0x1000, 0x80000000, REPORT | DISALLOW, REPORT | DISALLOW | IGNORE_CA, ~0u };
    IBackgroundCopyJobHttpOptions *options;
    IBackgroundCopyJob *job;
    unsigned int i;
    ULONG flags;
    HRESULT hr;

    if (!(job = create_job( L"http://localhost/file", &options ))) return;
    for (i = 0; i < ARRAY_SIZE(good); i++)
    {
        winetest_push_context( "%#lx", good[i] );
        hr = IBackgroundCopyJobHttpOptions_SetSecurityFlags( options, good[i] );
        ok( hr == S_OK, "got %#lx\n", hr );
        flags = 0xdeadbeef;
        hr = IBackgroundCopyJobHttpOptions_GetSecurityFlags( options, &flags );
        ok( hr == S_OK, "got %#lx\n", hr );
        ok( flags == good[i], "got %#lx\n", flags );
        winetest_pop_context();
    }

    /* nothing changes with a value that isn't known */
    hr = IBackgroundCopyJobHttpOptions_SetSecurityFlags( options, IGNORE_DATE );
    ok( hr == S_OK, "got %#lx\n", hr );
    for (i = 0; i < ARRAY_SIZE(bad); i++)
    {
        winetest_push_context( "%#lx", bad[i] );
        hr = IBackgroundCopyJobHttpOptions_SetSecurityFlags( options, bad[i] );
        ok( hr == E_NOTIMPL, "got %#lx\n", hr );
        flags = 0xdeadbeef;
        hr = IBackgroundCopyJobHttpOptions_GetSecurityFlags( options, &flags );
        ok( hr == S_OK, "got %#lx\n", hr );
        ok( flags == IGNORE_DATE, "got %#lx\n", flags );
        winetest_pop_context();
    }
    hr = IBackgroundCopyJobHttpOptions_GetSecurityFlags( options, NULL );
    ok( hr == HRESULT_FROM_WIN32( RPC_X_NULL_REF_POINTER ), "got %#lx\n", hr );

    hr = IBackgroundCopyJob_Cancel( job );
    ok( hr == S_OK, "got %#lx\n", hr );
    hr = IBackgroundCopyJobHttpOptions_SetSecurityFlags( options, 0 );
    ok( hr == BG_E_INVALID_STATE, "got %#lx\n", hr );
    IBackgroundCopyJobHttpOptions_Release( options );
    IBackgroundCopyJob_Release( job );
}

static void test_redirects( const CERT_CONTEXT *cert )
{
    WCHAR http_file[64], https_file[64], nothing[64];

    if (!start_server( &http_server, NULL )) return;
    if (!start_server( &https_server, cert ))
    {
        stop_server( &http_server );
        return;
    }
    swprintf( http_file, ARRAY_SIZE(http_file), L"%sfile", http_server.url );
    swprintf( https_file, ARRAY_SIZE(https_file), L"%sfile", https_server.url );
    swprintf( nothing, ARRAY_SIZE(nothing), L"%snothing", http_server.url );

    test_job( &http_server, "relative", 0, S_OK, FALSE, NULL );
    test_job( &http_server, "relative", REPORT, S_OK, FALSE, http_file );
    test_job( &http_server, "relative", DISALLOW, E_STATUS(302), FALSE, NULL );
    test_job( &http_server, "moved", REPORT, S_OK, FALSE, http_file );
    test_job( &http_server, "moved", DISALLOW, E_STATUS(301), FALSE, NULL );
    test_job( &http_server, "http", REPORT, S_OK, FALSE, http_file );
    test_job( &http_server, "missing", 0, E_STATUS(404), FALSE, NULL );
    test_job( &http_server, "missing", REPORT, E_STATUS(404), FALSE, nothing );
    test_job( &http_server, "file", DISALLOW, S_OK, FALSE, NULL );
    test_job( &http_server, "again", 0, E_REDIRECTS, TRUE, NULL );
    test_job( &http_server, "https", IGNORE_CA, S_OK, FALSE, NULL );
    test_job( &http_server, "https", IGNORE_CA | REPORT, S_OK, FALSE, https_file );
    test_job( &http_server, "https", IGNORE_CA | DISALLOW, E_STATUS(302), FALSE, NULL );
    test_job( &http_server, "https", REPORT, E_CA, FALSE, https_file );

    test_job( &https_server, "relative", IGNORE_CA | REPORT, S_OK, FALSE, https_file );
    test_job( &https_server, "again", IGNORE_CA, E_REDIRECTS, TRUE, NULL );
    /* to a page that everybody on the way can change only when the job says so */
    test_job( &https_server, "http", IGNORE_CA, E_STATUS(302), TRUE, NULL );
    test_job( &https_server, "http", IGNORE_CA | REPORT, E_STATUS(302), TRUE, NULL );
    test_job( &https_server, "http", IGNORE_CA | DISALLOW, E_STATUS(302), FALSE, NULL );
    test_job( &https_server, "http", IGNORE_CA | DISALLOW | TO_HTTP, E_STATUS(302), FALSE, NULL );
    test_job( &https_server, "http", IGNORE_CA | TO_HTTP, S_OK, FALSE, NULL );
    test_job( &https_server, "http", IGNORE_CA | TO_HTTP | REPORT, S_OK, FALSE, http_file );

    stop_server( &https_server );
    stop_server( &http_server );
}

/* A job doesn't get the connection of one that wanted to know less, and so the server gets no request. */
static void test_kept_connections( HCRYPTPROV prov )
{
    const CERT_CONTEXT *cert, *issuer;
    LONG count;

    issuer = create_certificate( prov, L"winetest issuer", NULL, FALSE, NULL );
    cert = create_certificate( prov, L"localhost", szOID_PKIX_KP_SERVER_AUTH, FALSE, issuer );
    if (start_server( &https_server, cert ))
    {
        test_job( &https_server, "keep", IGNORE_ALL, S_OK, FALSE, NULL );
        count = keep_requests;
        ok( count == 2, "got %ld requests\n", count );
        test_job( &https_server, "keep", 0, E_CA, FALSE, NULL );
        ok( keep_requests == count, "got %ld requests\n", keep_requests - count );
        test_job( &https_server, "keep", IGNORE_ALL, S_OK, FALSE, NULL );
        count = keep_requests;
        test_job( &https_server, "keep", IGNORE_ALL | CHECK, E_UNKNOWN, FALSE, NULL );
        ok( keep_requests == count, "got %ld requests\n", keep_requests - count );
        stop_server( &https_server );
    }
    CertFreeCertificateContext( cert );
    CertFreeCertificateContext( issuer );
}

static void test_certificates( HCRYPTPROV prov )
{
    static const struct
    {
        const char *test;
        const WCHAR *name;
        const char *usage;
        BOOL expired, issued;
        struct { ULONG flags; HRESULT error; } jobs[6];
        unsigned int count;
    }
    tests[] =
    {
        { "good", L"localhost", szOID_PKIX_KP_SERVER_AUTH, FALSE, FALSE,
          {{ 0, E_CA }, { CHECK, E_CA }, { IGNORE_ALL & ~IGNORE_CA, E_CA }, { IGNORE_CA, S_OK },
           /* there is nobody who could revoke it */
           { IGNORE_CA | CHECK, S_OK }}, 5 },
        { "another name", L"other.example", szOID_PKIX_KP_SERVER_AUTH, FALSE, FALSE,
          {{ IGNORE_NAME, E_CA }, { IGNORE_CA, E_NAME }, { IGNORE_CA | IGNORE_NAME, S_OK }}, 3 },
        { "expired", L"localhost", szOID_PKIX_KP_SERVER_AUTH, TRUE, FALSE,
          {{ IGNORE_DATE, E_CA }, { IGNORE_CA, E_DATE }, { IGNORE_CA | IGNORE_DATE, S_OK }}, 3 },
        { "another usage", L"localhost", szOID_PKIX_KP_CLIENT_AUTH, FALSE, FALSE,
          {{ IGNORE_USAGE, E_CA }, { IGNORE_CA | IGNORE_USAGE, S_OK }}, 2 },
        { "everything", L"other.example", szOID_PKIX_KP_CLIENT_AUTH, TRUE, FALSE,
          {{ 0, E_CA }, { IGNORE_CA, E_NAME }, { IGNORE_CA | IGNORE_NAME, E_DATE }, { IGNORE_ALL, S_OK }}, 4 },
        /* with an issuer, whose list nobody knows */
        { "issued", L"localhost", szOID_PKIX_KP_SERVER_AUTH, FALSE, TRUE,
          {{ 0, E_CA }, { CHECK, E_CA }, { IGNORE_CA, S_OK }, { IGNORE_CA | CHECK, E_UNKNOWN }, { IGNORE_ALL | CHECK, E_UNKNOWN }}, 5 },
        { "issued, another name", L"other.example", szOID_PKIX_KP_SERVER_AUTH, FALSE, TRUE,
          {{ IGNORE_CA | CHECK, E_NAME }, { IGNORE_CA | IGNORE_NAME | CHECK, E_UNKNOWN }}, 2 },
        { "issued, expired", L"localhost", szOID_PKIX_KP_SERVER_AUTH, TRUE, TRUE,
          {{ IGNORE_CA | CHECK, E_DATE }, { IGNORE_CA | IGNORE_DATE | CHECK, E_UNKNOWN }}, 2 },
        { "issued, another usage", L"localhost", szOID_PKIX_KP_CLIENT_AUTH, FALSE, TRUE,
          {{ IGNORE_CA | CHECK, E_UNKNOWN }}, 1 },
    };
    const CERT_CONTEXT *cert, *issuer;
    unsigned int i, j;

    issuer = create_certificate( prov, L"winetest issuer", NULL, FALSE, NULL );
    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        winetest_push_context( "%s", tests[i].test );
        cert = create_certificate( prov, tests[i].name, tests[i].usage, tests[i].expired, tests[i].issued ? issuer : NULL );
        if (start_server( &https_server, cert ))
        {
            for (j = 0; j < tests[i].count; j++)
                test_job( &https_server, "file", tests[i].jobs[j].flags, tests[i].jobs[j].error, FALSE, NULL );
            stop_server( &https_server );
        }
        CertFreeCertificateContext( cert );
        winetest_pop_context();
    }
    CertFreeCertificateContext( issuer );
}

START_TEST(https)
{
    const CERT_CONTEXT *cert;
    WCHAR dir[MAX_PATH];
    HCRYPTPROV prov;
    HCRYPTKEY key;
    WSADATA data;
    HRESULT hr;
    BOOL ret;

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
    GetTempPathW( ARRAY_SIZE(dir), dir );
    swprintf( target, ARRAY_SIZE(target), L"%swinetest-qms-%lu", dir, GetCurrentProcessId() );
    swprintf( container, ARRAY_SIZE(container), L"winetest-qmgr-%lu", GetCurrentProcessId() );
    ret = CryptAcquireContextW( &prov, container, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_NEWKEYSET );
    ok( ret, "got %#lx\n", GetLastError() );
    ret = CryptGenKey( prov, AT_KEYEXCHANGE, 2048 << 16, &key );
    ok( ret, "got %#lx\n", GetLastError() );

    test_flags();
    cert = create_certificate( prov, L"localhost", szOID_PKIX_KP_SERVER_AUTH, FALSE, NULL );
    test_redirects( cert );
    CertFreeCertificateContext( cert );
    test_certificates( prov );
    test_kept_connections( prov );

    CryptDestroyKey( key );
    CryptReleaseContext( prov, 0 );
    CryptAcquireContextW( &prov, container, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_DELETEKEYSET );
    IBackgroundCopyManager_Release( manager );
    WSACleanup();
    CoUninitialize();
}
