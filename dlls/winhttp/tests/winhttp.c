/*
 * WinHTTP - tests
 *
 * Copyright 2008 Google (Zac Brown)
 * Copyright 2015 Dmitry Timoshkov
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
#include <stdarg.h>
#include <windef.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <schannel.h>
#include <winhttp.h>
#include <wincrypt.h>
#include <sspi.h>
#include <winreg.h>
#include <initguid.h>
#include <httprequest.h>
#include <httprequestid.h>

#include "wine/test.h"

DEFINE_GUID(GUID_NULL,0,0,0,0,0,0,0,0,0,0,0);

static DWORD (WINAPI *pWinHttpWebSocketClose)(HINTERNET,USHORT,void*,DWORD);
static HINTERNET (WINAPI *pWinHttpWebSocketCompleteUpgrade)(HINTERNET,DWORD_PTR);
static DWORD (WINAPI *pWinHttpWebSocketQueryCloseStatus)(HINTERNET,USHORT*,void*,DWORD,DWORD*);
static DWORD (WINAPI *pWinHttpWebSocketReceive)(HINTERNET,void*,DWORD,DWORD*,WINHTTP_WEB_SOCKET_BUFFER_TYPE*);
static DWORD (WINAPI *pWinHttpWebSocketSend)(HINTERNET,WINHTTP_WEB_SOCKET_BUFFER_TYPE,void*,DWORD);
static DWORD (WINAPI *pWinHttpWebSocketShutdown)(HINTERNET,USHORT,void*,DWORD);

static BOOL proxy_active(void)
{
    WINHTTP_PROXY_INFO proxy_info;
    BOOL active = FALSE;

    SetLastError(0xdeadbeef);
    if (WinHttpGetDefaultProxyConfiguration(&proxy_info))
    {
        ok( GetLastError() == ERROR_SUCCESS, "got %lu\n", GetLastError() );
        active = (proxy_info.lpszProxy != NULL);
        if (active)
            GlobalFree(proxy_info.lpszProxy);
        if (proxy_info.lpszProxyBypass != NULL)
            GlobalFree(proxy_info.lpszProxyBypass);
    }
    else
       active = FALSE;

    return active;
}

static void test_WinHttpQueryOption(void)
{
    BOOL ret;
    HINTERNET session, request, connection;
    DWORD feature, size;
    WINHTTP_SECURITY_INFO info;

    SetLastError(0xdeadbeef);
    session = WinHttpOpen(L"winetest", 0, 0, 0, 0);
    ok( session != NULL, "WinHttpOpen failed to open session, error %lu\n", GetLastError() );

    SetLastError(0xdeadbeef);
    ret = WinHttpQueryOption(session, WINHTTP_OPTION_REDIRECT_POLICY, NULL, NULL);
    ok( !ret, "should fail to set redirect policy %lu\n", GetLastError() );
    ok( GetLastError() == ERROR_INVALID_PARAMETER, "expected ERROR_INVALID_PARAMETER, got %lu\n", GetLastError() );

    size = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryOption(session, WINHTTP_OPTION_REDIRECT_POLICY, NULL, &size);
    ok(!ret, "should fail to query option\n");
    ok( GetLastError() == ERROR_INSUFFICIENT_BUFFER, "expected ERROR_INSUFFICIENT_BUFFER, got %lu\n", GetLastError() );
    ok( size == 4, "expected 4, got %lu\n", size );

    feature = 0xdeadbeef;
    size = sizeof(feature) - 1;
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryOption(session, WINHTTP_OPTION_REDIRECT_POLICY, &feature, &size);
    ok(!ret, "should fail to query option\n");
    ok( GetLastError() == ERROR_INSUFFICIENT_BUFFER, "expected ERROR_INSUFFICIENT_BUFFER, got %lu\n", GetLastError() );
    ok( size == 4, "expected 4, got %lu\n", size );

    feature = 0xdeadbeef;
    size = sizeof(feature) + 1;
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryOption(session, WINHTTP_OPTION_WORKER_THREAD_COUNT, &feature, &size);
    ok(ret, "failed to query option %lu\n", GetLastError());
    ok(GetLastError() == ERROR_SUCCESS, "got %lu\n", GetLastError());
    ok(size == sizeof(feature), "WinHttpQueryOption should set the size: %lu\n", size);
    ok(feature == 0, "got unexpected WINHTTP_OPTION_WORKER_THREAD_COUNT %#lx\n", feature);

    feature = 0xdeadbeef;
    size = sizeof(feature) + 1;
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryOption(session, WINHTTP_OPTION_REDIRECT_POLICY, &feature, &size);
    ok(ret, "failed to query option %lu\n", GetLastError());
    ok(GetLastError() == ERROR_SUCCESS, "got %lu\n", GetLastError());
    ok(size == sizeof(feature), "WinHttpQueryOption should set the size: %lu\n", size);
    ok(feature == WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP,
       "expected WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP, got %#lx\n", feature);

    SetLastError(0xdeadbeef);
    ret = WinHttpSetOption(session, WINHTTP_OPTION_REDIRECT_POLICY, NULL, sizeof(feature));
    ok(!ret, "should fail to set redirect policy %lu\n", GetLastError());
    ok(GetLastError() == ERROR_INVALID_PARAMETER,
       "expected ERROR_INVALID_PARAMETER, got %lu\n", GetLastError());

    feature = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    SetLastError(0xdeadbeef);
    ret = WinHttpSetOption(session, WINHTTP_OPTION_REDIRECT_POLICY, &feature, sizeof(feature) - 1);
    ok(!ret, "should fail to set redirect policy %lu\n", GetLastError());
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER,
       "expected ERROR_INSUFFICIENT_BUFFER, got %lu\n", GetLastError());

    feature = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    SetLastError(0xdeadbeef);
    ret = WinHttpSetOption(session, WINHTTP_OPTION_REDIRECT_POLICY, &feature, sizeof(feature) + 1);
    ok(!ret, "should fail to set redirect policy %lu\n", GetLastError());
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER,
       "expected ERROR_INSUFFICIENT_BUFFER, got %lu\n", GetLastError());

    feature = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    SetLastError(0xdeadbeef);
    ret = WinHttpSetOption(session, WINHTTP_OPTION_REDIRECT_POLICY, &feature, sizeof(feature));
    ok(ret, "failed to set redirect policy %lu\n", GetLastError());

    feature = 0xdeadbeef;
    size = sizeof(feature);
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryOption(session, WINHTTP_OPTION_REDIRECT_POLICY, &feature, &size);
    ok(ret, "failed to query option %lu\n", GetLastError());
    ok(feature == WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS,
       "expected WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS, got %#lx\n", feature);

    feature = WINHTTP_DISABLE_COOKIES;
    SetLastError(0xdeadbeef);
    ret = WinHttpSetOption(session, WINHTTP_OPTION_DISABLE_FEATURE, &feature, sizeof(feature));
    ok(!ret, "should fail to set disable feature for a session\n");
    ok(GetLastError() == ERROR_WINHTTP_INCORRECT_HANDLE_TYPE,
       "expected ERROR_WINHTTP_INCORRECT_HANDLE_TYPE, got %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    connection = WinHttpConnect(session, L"test.winehq.org", INTERNET_DEFAULT_HTTP_PORT, 0);
    ok(connection != NULL, "WinHttpConnect failed to open a connection, error: %lu\n", GetLastError());

    feature = WINHTTP_DISABLE_COOKIES;
    SetLastError(0xdeadbeef);
    ret = WinHttpSetOption(connection, WINHTTP_OPTION_DISABLE_FEATURE, &feature, sizeof(feature));
    ok(!ret, "should fail to set disable feature for a connection\n");
    ok(GetLastError() == ERROR_WINHTTP_INCORRECT_HANDLE_TYPE,
       "expected ERROR_WINHTTP_INCORRECT_HANDLE_TYPE, got %lu\n", GetLastError());

    feature = WINHTTP_DECOMPRESSION_FLAG_ALL;
    ret = WinHttpSetOption(session, WINHTTP_OPTION_DECOMPRESSION, &feature, sizeof(feature));
    ok(ret, "failed to set option %lu\n", GetLastError());

    feature = 0xdeadbeef;
    size = sizeof(feature);
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryOption(session, WINHTTP_OPTION_DECOMPRESSION, &feature, &size);
    ok(!ret, "should fail to query option\n");
    ok( GetLastError() == ERROR_INVALID_PARAMETER, "expected ERROR_INVALID_PARAMETER, got %lu\n", GetLastError() );

    SetLastError(0xdeadbeef);
    request = WinHttpOpenRequest(connection, NULL, NULL, NULL, WINHTTP_NO_REFERER,
                                 WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
    if (request == NULL && GetLastError() == ERROR_WINHTTP_NAME_NOT_RESOLVED)
    {
        skip("Network unreachable, skipping the test\n");
        goto done;
    }

    feature = 0xdeadbeef;
    size = sizeof(feature);
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryOption(connection, WINHTTP_OPTION_WORKER_THREAD_COUNT, &feature, &size);
    ok(ret, "query WINHTTP_OPTION_WORKER_THREAD_COUNT failed for a request\n");
    ok(GetLastError() == ERROR_SUCCESS, "got unexpected error %lu\n", GetLastError());
    ok(size == sizeof(feature), "WinHttpQueryOption should set the size: %lu\n", size);
    ok(feature == 0, "got unexpected WINHTTP_OPTION_WORKER_THREAD_COUNT %#lx\n", feature);

    feature = 0xdeadbeef;
    size = sizeof(feature);
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryOption(request, WINHTTP_OPTION_WORKER_THREAD_COUNT, &feature, &size);
    ok(ret, "query WINHTTP_OPTION_WORKER_THREAD_COUNT failed for a request\n");
    ok(GetLastError() == ERROR_SUCCESS, "got unexpected error %lu\n", GetLastError());
    ok(size == sizeof(feature), "WinHttpQueryOption should set the size: %lu\n", size);
    ok(feature == 0, "got unexpected WINHTTP_OPTION_WORKER_THREAD_COUNT %#lx\n", feature);

    feature = 0xdeadbeef;
    size = sizeof(feature);
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryOption(request, WINHTTP_OPTION_DISABLE_FEATURE, &feature, &size);
    ok(!ret, "should fail to query disable feature for a request\n");
    ok(GetLastError() == ERROR_INVALID_PARAMETER,
       "expected ERROR_INVALID_PARAMETER, got %lu\n", GetLastError());

    feature = 0;
    size = sizeof(feature);
    SetLastError(0xdeadbeef);
    ret = WinHttpSetOption(request, WINHTTP_OPTION_DISABLE_FEATURE, &feature, sizeof(feature));
    ok(ret, "failed to set feature %lu\n", GetLastError());

    feature = 0xffffffff;
    size = sizeof(feature);
    SetLastError(0xdeadbeef);
    ret = WinHttpSetOption(request, WINHTTP_OPTION_DISABLE_FEATURE, &feature, sizeof(feature));
    ok(ret, "failed to set feature %lu\n", GetLastError());

    feature = WINHTTP_DISABLE_COOKIES;
    size = sizeof(feature);
    SetLastError(0xdeadbeef);
    ret = WinHttpSetOption(request, WINHTTP_OPTION_DISABLE_FEATURE, &feature, sizeof(feature));
    ok(ret, "failed to set feature %lu\n", GetLastError());

    size = 0;
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryOption(request, WINHTTP_OPTION_DISABLE_FEATURE, NULL, &size);
    ok(!ret, "should fail to query disable feature for a request\n");
    ok(GetLastError() == ERROR_INVALID_PARAMETER,
       "expected ERROR_INVALID_PARAMETER, got %lu\n", GetLastError());

    feature = 0xdeadbeef;
    size = sizeof(feature);
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryOption(request, WINHTTP_OPTION_ENABLE_FEATURE, &feature, &size);
    ok(!ret, "should fail to query enabled features for a request\n");
    ok(feature == 0xdeadbeef, "expect feature 0xdeadbeef, got %#lx\n", feature);
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "expected ERROR_INVALID_PARAMETER, got %lu\n", GetLastError());

    feature = WINHTTP_ENABLE_SSL_REVOCATION;
    SetLastError(0xdeadbeef);
    ret = WinHttpSetOption(request, WINHTTP_OPTION_ENABLE_FEATURE, 0, sizeof(feature));
    ok(!ret, "should fail to enable WINHTTP_ENABLE_SSL_REVOCATION with invalid parameters\n");
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "expected ERROR_INVALID_PARAMETER, got %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = WinHttpSetOption(request, WINHTTP_OPTION_ENABLE_FEATURE, &feature, 0);
    ok(!ret, "should fail to enable WINHTTP_ENABLE_SSL_REVOCATION with invalid parameters\n");
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "expected ERROR_INVALID_PARAMETER, got %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = WinHttpSetOption(request, WINHTTP_OPTION_ENABLE_FEATURE, &feature, sizeof(feature));
    ok(ret, "failed to set feature\n");
    ok(GetLastError() == NO_ERROR || broken(GetLastError() == 0xdeadbeef), /* Doesn't set error code on Vista or older */
       "expected NO_ERROR, got %lu\n", GetLastError());

    feature = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    ret = WinHttpSetOption(request, WINHTTP_OPTION_ENABLE_FEATURE, &feature, sizeof(feature));
    ok(!ret, "should fail to enable WINHTTP_ENABLE_SSL_REVOCATION with invalid parameters\n");
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "expected ERROR_INVALID_PARAMETER, got %lu\n", GetLastError());

    feature = 6;
    size = sizeof(feature);
    ret = WinHttpSetOption(request, WINHTTP_OPTION_CONNECT_RETRIES, &feature, sizeof(feature));
    ok(ret, "failed to set WINHTTP_OPTION_CONNECT_RETRIES %lu\n", GetLastError());

    feature = WINHTTP_DECOMPRESSION_FLAG_ALL;
    ret = WinHttpSetOption(request, WINHTTP_OPTION_DECOMPRESSION, &feature, sizeof(feature));
    ok(ret, "failed to set option %lu\n", GetLastError());

    feature = 0xdeadbeef;
    size = sizeof(feature);
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryOption(request, WINHTTP_OPTION_DECOMPRESSION, &feature, &size);
    ok(!ret, "should fail to query option\n");
    ok( GetLastError() == ERROR_INVALID_PARAMETER, "expected ERROR_INVALID_PARAMETER, got %lu\n", GetLastError() );

    size = sizeof(info);
    info.ConnectionInfo.dwProtocol = 0xdeadbeef;
    info.ConnectionInfo.dwCipherStrength = 0xdeadbeef;
    ret = WinHttpQueryOption(request, WINHTTP_OPTION_SECURITY_INFO, &info, &size);
    ok(ret || broken(!ret && GetLastError() == ERROR_INVALID_PARAMETER) /* win10 <= 1909 */, "got %lu\n", GetLastError());
    if (ret)
    {
        ok(info.ConnectionInfo.dwProtocol == 0, "got %lu\n", info.ConnectionInfo.dwProtocol);
        ok(info.ConnectionInfo.dwCipherStrength == 0, "got %lu\n", info.ConnectionInfo.dwCipherStrength);
    }

    SetLastError(0xdeadbeef);
    ret = WinHttpCloseHandle(request);
    ok(ret, "WinHttpCloseHandle failed on closing request: %lu\n", GetLastError());

done:
    SetLastError(0xdeadbeef);
    ret = WinHttpCloseHandle(connection);
    ok(ret, "WinHttpCloseHandle failed on closing connection: %lu\n", GetLastError());
    SetLastError(0xdeadbeef);
    ret = WinHttpCloseHandle(session);
    ok(ret, "WinHttpCloseHandle failed on closing session: %lu\n", GetLastError());
}

static void test_WinHttpOpenRequest (void)
{
    BOOL ret;
    HINTERNET session, request, connection;
    DWORD err;

    SetLastError(0xdeadbeef);
    session = WinHttpOpen(L"winetest", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    err = GetLastError();
    ok(session != NULL, "WinHttpOpen failed to open session.\n");
    ok(err == ERROR_SUCCESS, "got %lu\n", err);

    /* Test with a bad server name */
    SetLastError(0xdeadbeef);
    connection = WinHttpConnect(session, NULL, INTERNET_DEFAULT_HTTP_PORT, 0);
    err = GetLastError();
    ok (connection == NULL, "WinHttpConnect succeeded in opening connection to NULL server argument.\n");
    ok(err == ERROR_INVALID_PARAMETER, "Expected ERROR_INVALID_PARAMETER, got %lu.\n", err);

    /* Test with a valid server name */
    SetLastError(0xdeadbeef);
    connection = WinHttpConnect (session, L"test.winehq.org", INTERNET_DEFAULT_HTTP_PORT, 0);
    err = GetLastError();
    ok(connection != NULL, "WinHttpConnect failed to open a connection, error: %lu.\n", err);
    ok(err == ERROR_SUCCESS, "got %lu\n", err);

    SetLastError(0xdeadbeef);
    request = WinHttpOpenRequest(connection, NULL, NULL, NULL, WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
    err = GetLastError();
    if (request == NULL && err == ERROR_WINHTTP_NAME_NOT_RESOLVED)
    {
        skip("Network unreachable, skipping.\n");
        goto done;
    }
    ok(request != NULL, "WinHttpOpenrequest failed to open a request, error: %lu.\n", err);
    ok(err == ERROR_SUCCESS, "got %lu\n", err);

    SetLastError(0xdeadbeef);
    ret = WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, NULL, 0, 0, 0);
    err = GetLastError();
    if (!ret && (err == ERROR_WINHTTP_CANNOT_CONNECT || err == ERROR_WINHTTP_TIMEOUT))
    {
        skip("Connection failed, skipping.\n");
        goto done;
    }
    ok(ret, "WinHttpSendRequest failed: %lu\n", err);
    ok(err == ERROR_SUCCESS, "got %lu\n", err);

    SetLastError(0xdeadbeef);
    ret = WinHttpCloseHandle(request);
    err = GetLastError();
    ok(ret, "WinHttpCloseHandle failed on closing request, got %lu.\n", err);
    ok(err == ERROR_SUCCESS, "got %lu\n", err);

 done:
    ret = WinHttpCloseHandle(connection);
    ok(ret == TRUE, "WinHttpCloseHandle failed on closing connection, got %d.\n", ret);
    ret = WinHttpCloseHandle(session);
    ok(ret == TRUE, "WinHttpCloseHandle failed on closing session, got %d.\n", ret);

}

static void test_empty_headers_param(void)
{
    HINTERNET ses, con, req;
    DWORD err;
    BOOL ret;

    ses = WinHttpOpen(L"winetest", 0, NULL, NULL, 0);
    ok(ses != NULL, "failed to open session %lu\n", GetLastError());

    con = WinHttpConnect(ses, L"test.winehq.org", 80, 0);
    ok(con != NULL, "failed to open a connection %lu\n", GetLastError());

    req = WinHttpOpenRequest(con, NULL, NULL, NULL, NULL, NULL, 0);
    ok(req != NULL, "failed to open a request %lu\n", GetLastError());

    ret = WinHttpSendRequest(req, L"", 0, NULL, 0, 0, 0);
    err = GetLastError();
    if (!ret && (err == ERROR_WINHTTP_CANNOT_CONNECT || err == ERROR_WINHTTP_TIMEOUT))
    {
        skip("connection failed, skipping\n");
        goto done;
    }
    ok(ret, "failed to send request %lu\n", GetLastError());

 done:
    WinHttpCloseHandle(req);
    WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
}

static void test_WinHttpSendRequest (void)
{
    static const WCHAR content_type[] = L"Content-Type: application/x-www-form-urlencoded";
    static char post_data[] = "mode=Test";
    static const char test_post[] = "mode => Test\0\n";
    HINTERNET session, request, connection;
    DWORD header_len, optional_len, total_len, bytes_rw, size, err, disable, len;
    DWORD_PTR context;
    BOOL ret;
    CHAR buffer[256];
    WCHAR method[8];
    int i;

    header_len = -1L;
    total_len = optional_len = sizeof(post_data);
    memset(buffer, 0xff, sizeof(buffer));

    session = WinHttpOpen(L"winetest", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    ok(session != NULL, "WinHttpOpen failed to open session.\n");

    connection = WinHttpConnect (session, L"test.winehq.org", INTERNET_DEFAULT_HTTP_PORT, 0);
    ok(connection != NULL, "WinHttpConnect failed to open a connection, error: %lu\n", GetLastError());

    request = WinHttpOpenRequest(connection, L"POST", L"tests/post.php", NULL, WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_BYPASS_PROXY_CACHE);
    if (request == NULL && GetLastError() == ERROR_WINHTTP_NAME_NOT_RESOLVED)
    {
        skip("Network unreachable, skipping.\n");
        goto done;
    }
    ok(request != NULL, "WinHttpOpenrequest failed to open a request, error: %lu\n", GetLastError());
    if (!request) goto done;

    method[0] = 0;
    len = sizeof(method);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_REQUEST_METHOD, NULL, method, &len, NULL);
    ok(ret, "got %lu\n", GetLastError());
    ok(len == lstrlenW(L"POST") * sizeof(WCHAR), "got %lu\n", len);
    ok(!lstrcmpW(method, L"POST"), "got %s\n", wine_dbgstr_w(method));

    context = 0xdeadbeef;
    ret = WinHttpSetOption(request, WINHTTP_OPTION_CONTEXT_VALUE, &context, sizeof(context));
    ok(ret, "WinHttpSetOption failed: %lu\n", GetLastError());

    /* writing more data than promised by the content-length header causes an error when the connection
       is reused, so disable keep-alive */
    disable = WINHTTP_DISABLE_KEEP_ALIVE;
    ret = WinHttpSetOption(request, WINHTTP_OPTION_DISABLE_FEATURE, &disable, sizeof(disable));
    ok(ret, "WinHttpSetOption failed: %lu\n", GetLastError());

    context++;
    ret = WinHttpSendRequest(request, content_type, header_len, post_data, optional_len, total_len, context);
    err = GetLastError();
    if (!ret && (err == ERROR_WINHTTP_CANNOT_CONNECT || err == ERROR_WINHTTP_TIMEOUT))
    {
        skip("connection failed, skipping\n");
        goto done;
    }
    ok(ret == TRUE, "WinHttpSendRequest failed: %lu\n", GetLastError());

    context = 0;
    size = sizeof(context);
    ret = WinHttpQueryOption(request, WINHTTP_OPTION_CONTEXT_VALUE, &context, &size);
    ok(ret, "WinHttpQueryOption failed: %lu\n", GetLastError());
    ok(context == 0xdeadbef0, "expected 0xdeadbef0, got %#Ix\n", context);

    for (i = 3; post_data[i]; i++)
    {
        bytes_rw = -1;
        SetLastError(0xdeadbeef);
        ret = WinHttpWriteData(request, &post_data[i], 1, &bytes_rw);
        if (ret)
        {
          ok(GetLastError() == ERROR_SUCCESS, "Expected ERROR_SUCCESS got %lu\n", GetLastError());
          ok(bytes_rw == 1, "WinHttpWriteData failed, wrote %lu bytes instead of 1 byte\n", bytes_rw);
        }
        else /* Since we already passed all optional data in WinHttpSendRequest Win7 fails our WinHttpWriteData call */
        {
          ok(GetLastError() == ERROR_INVALID_PARAMETER, "Expected ERROR_INVALID_PARAMETER got %lu\n", GetLastError());
          ok(bytes_rw == -1, "Expected bytes_rw to remain unchanged.\n");
        }
    }

    SetLastError(0xdeadbeef);
    ret = WinHttpReceiveResponse(request, NULL);
    ok(GetLastError() == ERROR_SUCCESS, "got %lu\n", GetLastError());
    ok(ret == TRUE, "WinHttpReceiveResponse failed: %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_ORIG_URI, NULL, NULL, &len, NULL);
    ok(!ret && GetLastError() == ERROR_WINHTTP_HEADER_NOT_FOUND, "got %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_MAX + 1, NULL, NULL, &len, NULL);
    ok(!ret && GetLastError() == ERROR_INVALID_PARAMETER, "got %lu\n", GetLastError());

    bytes_rw = -1;
    ret = WinHttpReadData(request, buffer, sizeof(buffer) - 1, &bytes_rw);
    ok(ret == TRUE, "WinHttpReadData failed: %lu\n", GetLastError());

    ok(bytes_rw == sizeof(test_post) - 1, "Read %lu bytes\n", bytes_rw);
    ok(!memcmp(buffer, test_post, sizeof(test_post) - 1), "Data read did not match.\n");

 done:
    ret = WinHttpCloseHandle(request);
    ok(ret == TRUE, "WinHttpCloseHandle failed on closing request, got %d.\n", ret);
    ret = WinHttpCloseHandle(connection);
    ok(ret == TRUE, "WinHttpCloseHandle failed on closing connection, got %d.\n", ret);
    ret = WinHttpCloseHandle(session);
    ok(ret == TRUE, "WinHttpCloseHandle failed on closing session, got %d.\n", ret);
}

static void test_connect_error(void)
{
    static const WCHAR content_type[] = L"Content-Type: application/x-www-form-urlencoded";
    DWORD header_len, optional_len, total_len, err, t1, t2;
    HINTERNET session, request, connection;
    static char post_data[] = "mode=Test";
    BOOL ret;

    header_len = ~0u;
    total_len = optional_len = sizeof(post_data);

    session = WinHttpOpen(L"winetest", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
            WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    ok(!!session, "WinHttpOpen failed to open session.\n");

    connection = WinHttpConnect (session, L"127.0.0.1", 12345, 0);
    ok(!!connection, "WinHttpConnect failed to open a connection, error %lu.\n", GetLastError());

    request = WinHttpOpenRequest(connection, L"POST", L"tests/post.php", NULL, WINHTTP_NO_REFERER,
            WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_BYPASS_PROXY_CACHE);
    ok(!!request, "WinHttpOpenrequest failed to open a request, error: %lu\n", GetLastError());

    t1 = GetTickCount();
    ret = WinHttpSendRequest(request, content_type, header_len, post_data, optional_len, total_len, 0);
    t2 = GetTickCount();
    err = GetLastError();
    ok(!ret, "WinHttpSendRequest() succeeded.\n");
    ok(err == ERROR_WINHTTP_CANNOT_CONNECT, "Got unexpected err %lu.\n", err);
    ok(t2 - t1 < 5000, "Unexpected connect failure delay %lums.\n", t2 - t1);

    WinHttpCloseHandle(request);
    WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
}

static void test_WinHttpTimeFromSystemTime(void)
{
    BOOL ret;
    static const SYSTEMTIME time = {2008, 7, 1, 28, 10, 5, 52, 0};
    WCHAR time_string[WINHTTP_TIME_FORMAT_BUFSIZE+1];
    DWORD err;

    SetLastError(0xdeadbeef);
    ret = WinHttpTimeFromSystemTime(&time, NULL);
    err = GetLastError();
    ok(!ret, "WinHttpTimeFromSystemTime succeeded\n");
    ok(err == ERROR_INVALID_PARAMETER, "got %lu\n", err);

    SetLastError(0xdeadbeef);
    ret = WinHttpTimeFromSystemTime(NULL, time_string);
    err = GetLastError();
    ok(!ret, "WinHttpTimeFromSystemTime succeeded\n");
    ok(err == ERROR_INVALID_PARAMETER, "got %lu\n", err);

    SetLastError(0xdeadbeef);
    ret = WinHttpTimeFromSystemTime(&time, time_string);
    err = GetLastError();
    ok(ret, "WinHttpTimeFromSystemTime failed: %lu\n", err);
    ok(err == ERROR_SUCCESS, "got %lu\n", err);
    ok(!memcmp(time_string, L"Mon, 28 Jul 2008 10:05:52 GMT", sizeof(L"Mon, 28 Jul 2008 10:05:52 GMT")),
        "Time string returned did not match expected time string.\n");
}

static void test_WinHttpTimeToSystemTime(void)
{
    BOOL ret;
    SYSTEMTIME time;
    static const SYSTEMTIME expected_time = {2008, 7, 1, 28, 10, 5, 52, 0};
    DWORD err;

    SetLastError(0xdeadbeef);
    ret = WinHttpTimeToSystemTime(L"Mon, 28 Jul 2008 10:05:52 GMT\n", NULL);
    err = GetLastError();
    ok(!ret, "WinHttpTimeToSystemTime succeeded\n");
    ok(err == ERROR_INVALID_PARAMETER, "got %lu\n", err);

    SetLastError(0xdeadbeef);
    ret = WinHttpTimeToSystemTime(NULL, &time);
    err = GetLastError();
    ok(!ret, "WinHttpTimeToSystemTime succeeded\n");
    ok(err == ERROR_INVALID_PARAMETER, "got %lu\n", err);

    SetLastError(0xdeadbeef);
    ret = WinHttpTimeToSystemTime(L"Mon, 28 Jul 2008 10:05:52 GMT\n", &time);
    err = GetLastError();
    ok(ret, "WinHttpTimeToSystemTime failed: %lu\n", err);
    ok(err == ERROR_SUCCESS, "got %lu\n", err);
    ok(memcmp(&time, &expected_time, sizeof(SYSTEMTIME)) == 0,
        "Returned SYSTEMTIME structure did not match expected SYSTEMTIME structure.\n");

    SetLastError(0xdeadbeef);
    ret = WinHttpTimeToSystemTime(L" mon 28 jul 2008 10 05 52\n", &time);
    err = GetLastError();
    ok(ret, "WinHttpTimeToSystemTime failed: %lu\n", err);
    ok(err == ERROR_SUCCESS, "got %lu\n", err);
    ok(memcmp(&time, &expected_time, sizeof(SYSTEMTIME)) == 0,
        "Returned SYSTEMTIME structure did not match expected SYSTEMTIME structure.\n");
}

static void test_WinHttpAddHeaders(void)
{
    static const WCHAR test_header_begin[] =
        {'P','O','S','T',' ','/','p','o','s','t','t','e','s','t','.','p','h','p',' ','H','T','T','P','/','1'};
    HINTERNET session, request, connection;
    BOOL ret, reverse;
    WCHAR buffer[MAX_PATH];
    WCHAR check_buffer[MAX_PATH];
    DWORD err, index, len, oldlen;

    static const WCHAR test_headers[][14] =
    {
        L"Warning:test1",
        L"Warning:test2",
        L"Warning:test3",
        L"Warning:test4",
        L"Warning:test5",
        L"Warning:test6",
        L"Warning:test7",
        L"",
        L":",
        L"a:",
        L":b",
        L"cd",
        L" e :f",
        L"field: value ",
        L"name: value",
        L"name:",
        L"g : value",
    };
    static const WCHAR test_indices[][6] =
    {
        L"test1",
        L"test2",
        L"test3",
        L"test4",
    };

    session = WinHttpOpen(L"winetest", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    ok(session != NULL, "WinHttpOpen failed to open session.\n");

    connection = WinHttpConnect (session, L"test.winehq.org", INTERNET_DEFAULT_HTTP_PORT, 0);
    ok(connection != NULL, "WinHttpConnect failed to open a connection, error: %lu\n", GetLastError());

    request = WinHttpOpenRequest(connection, L"POST", L"/posttest.php", NULL, WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
    if (request == NULL && GetLastError() == ERROR_WINHTTP_NAME_NOT_RESOLVED)
    {
        skip("Network unreachable, skipping.\n");
        goto done;
    }
    ok(request != NULL, "WinHttpOpenRequest failed to open a request, error: %lu\n", GetLastError());

    index = 0;
    len = sizeof(buffer);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM | WINHTTP_QUERY_FLAG_REQUEST_HEADERS,
                              L"Warning", buffer, &len, &index);
    ok(ret == FALSE, "WinHttpQueryHeaders unexpectedly succeeded, found 'Warning' header.\n");
    SetLastError(0xdeadbeef);
    ret = WinHttpAddRequestHeaders(request, test_headers[0], -1L, WINHTTP_ADDREQ_FLAG_ADD);
    err = GetLastError();
    ok(ret, "WinHttpAddRequestHeaders failed to add new header, got %d with error %lu\n", ret, err);
    ok(err == ERROR_SUCCESS, "got %lu\n", err);

    index = 0;
    len = sizeof(buffer);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM | WINHTTP_QUERY_FLAG_REQUEST_HEADERS,
                              L"Warning", buffer, &len, &index);
    ok(ret == TRUE, "WinHttpQueryHeaders failed: %lu\n", GetLastError());
    ok(index == 1, "WinHttpQueryHeaders failed: header index not incremented\n");
    ok(!memcmp(buffer, test_indices[0], sizeof(test_indices[0])),
       "WinHttpQueryHeaders failed: incorrect string returned\n");
    ok(len == 5 * sizeof(WCHAR), "WinHttpQueryHeaders failed: invalid length returned, expected 5, got %lu\n", len);

    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM | WINHTTP_QUERY_FLAG_REQUEST_HEADERS,
                              L"Warning", buffer, &len, &index);
    ok(ret == FALSE, "WinHttpQueryHeaders unexpectedly succeeded, second index should not exist.\n");

    /* Try to fetch the header info with a buffer that's big enough to fit the
     * string but not the NULL terminator.
     */
    index = 0;
    len = 5*sizeof(WCHAR);
    memset(check_buffer, 0xab, sizeof(check_buffer));
    memcpy(buffer, check_buffer, sizeof(buffer));
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM | WINHTTP_QUERY_FLAG_REQUEST_HEADERS,
                              L"Warning", buffer, &len, &index);
    ok(ret == FALSE, "WinHttpQueryHeaders unexpectedly succeeded with a buffer that's too small.\n");
    ok(memcmp(buffer, check_buffer, sizeof(buffer)) == 0,
            "WinHttpQueryHeaders failed, modified the buffer when it should not have.\n");
    ok(len == 6 * sizeof(WCHAR), "WinHttpQueryHeaders returned invalid length, expected 12, got %lu\n", len);

    /* Try with a NULL buffer */
    index = 0;
    len = sizeof(buffer);
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_RAW_HEADERS_CRLF | WINHTTP_QUERY_FLAG_REQUEST_HEADERS,
                              L"Warning", NULL, &len, &index);
    ok(ret == FALSE, "WinHttpQueryHeaders unexpectedly succeeded.\n");
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER, "Expected ERROR_INSUFFICIENT_BUFFER, got %lu\n", GetLastError());
    ok(len > 40, "WinHttpQueryHeaders returned invalid length: expected greater than 40, got %lu\n", len);
    ok(index == 0, "WinHttpQueryHeaders incorrectly incremented header index.\n");

    /* Try with a NULL buffer and a length that's too small */
    index = 0;
    len = 10;
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_RAW_HEADERS_CRLF | WINHTTP_QUERY_FLAG_REQUEST_HEADERS,
                              L"Warning", NULL, &len, &index);
    ok(ret == FALSE, "WinHttpQueryHeaders unexpectedly succeeded.\n");
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER,
        "WinHttpQueryHeaders set incorrect error: expected ERROR_INSUFFICIENT_BUFFER, got %lu\n", GetLastError());
    ok(len > 40, "WinHttpQueryHeaders returned invalid length: expected greater than 40, got %lu\n", len);
    ok(index == 0, "WinHttpQueryHeaders incorrectly incremented header index.\n");

    index = 0;
    len = 0;
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_RAW_HEADERS_CRLF | WINHTTP_QUERY_FLAG_REQUEST_HEADERS,
                              L"Warning", NULL, &len, &index);
    ok(ret == FALSE, "WinHttpQueryHeaders unexpectedly succeeded.\n");
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER,
        "WinHttpQueryHeaders set incorrect error: expected ERROR_INSUFFICIENT_BUFFER, got %lu\n", GetLastError());
    ok(len > 40, "WinHttpQueryHeaders returned invalid length: expected greater than 40, got %lu\n", len);
    ok(index == 0, "WinHttpQueryHeaders failed: index was incremented.\n");

    /* valid query */
    oldlen = len;
    index = 0;
    len = sizeof(buffer);
    memset(buffer, 0xff, sizeof(buffer));
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_RAW_HEADERS_CRLF | WINHTTP_QUERY_FLAG_REQUEST_HEADERS,
                              L"Warning", buffer, &len, &index);
    ok(ret == TRUE, "WinHttpQueryHeaders failed: got %d\n", ret);
    ok(len + sizeof(WCHAR) <= oldlen, "WinHttpQueryHeaders resulting length longer than advertized.\n");
    ok((len < sizeof(buffer) - sizeof(WCHAR)) && !buffer[len / sizeof(WCHAR)],
       "WinHttpQueryHeaders did not append NULL terminator\n");
    ok(len == lstrlenW(buffer) * sizeof(WCHAR), "WinHttpQueryHeaders returned incorrect length.\n");
    ok(!memcmp(buffer, test_header_begin, sizeof(test_header_begin)), "invalid beginning of header string.\n");
    ok(!memcmp(buffer + lstrlenW(buffer) - 4, L"\r\n\r\n", sizeof(L"\r\n\r\n")),
        "WinHttpQueryHeaders returned invalid end of header string.\n");
    ok(index == 0, "WinHttpQueryHeaders incremented header index.\n");

    index = 0;
    len = 0;
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_RAW_HEADERS | WINHTTP_QUERY_FLAG_REQUEST_HEADERS,
                              L"Warning", NULL, &len, &index);
    ok(ret == FALSE, "WinHttpQueryHeaders unexpectedly succeeded.\n");
    ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER,
        "WinHttpQueryHeaders set incorrect error: expected ERROR_INSUFFICIENT_BUFFER, got %lu\n", GetLastError());
    ok(len > 40, "WinHttpQueryHeaders returned invalid length: expected greater than 40, got %lu\n", len);
    ok(index == 0, "WinHttpQueryHeaders failed: index was incremented.\n");

    oldlen = len;
    index = 0;
    len = sizeof(buffer);
    memset(buffer, 0xff, sizeof(buffer));
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_RAW_HEADERS | WINHTTP_QUERY_FLAG_REQUEST_HEADERS,
                              L"Warning", buffer, &len, &index);
    ok(ret == TRUE, "WinHttpQueryHeaders failed %lu\n", GetLastError());
    ok(len + sizeof(WCHAR) <= oldlen, "resulting length longer than advertized\n");
    ok((len < sizeof(buffer) - sizeof(WCHAR)) && !buffer[len / sizeof(WCHAR)] && !buffer[len / sizeof(WCHAR) - 1],
        "no double NULL terminator\n");
    ok(!memcmp(buffer, test_header_begin, sizeof(test_header_begin)), "invalid beginning of header string.\n");
    ok(index == 0, "header index was incremented\n");

    /* tests for more indices */
    ret = WinHttpAddRequestHeaders(request, test_headers[1], -1L, WINHTTP_ADDREQ_FLAG_ADD);
    ok(ret == TRUE, "WinHttpAddRequestHeaders failed to add duplicate header: %d\n", ret);

    index = 0;
    len = sizeof(buffer);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM | WINHTTP_QUERY_FLAG_REQUEST_HEADERS,
                              L"Warning", buffer, &len, &index);
    ok(ret == TRUE, "WinHttpQueryHeaders failed: %lu\n", GetLastError());
    ok(index == 1, "WinHttpQueryHeaders failed to increment index.\n");
    ok(memcmp(buffer, test_indices[0], sizeof(test_indices[0])) == 0, "WinHttpQueryHeaders returned incorrect string.\n");

    len = sizeof(buffer);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM | WINHTTP_QUERY_FLAG_REQUEST_HEADERS,
                              L"Warning", buffer, &len, &index);
    ok(ret == TRUE, "WinHttpQueryHeaders failed: %lu\n", GetLastError());
    ok(index == 2, "WinHttpQueryHeaders failed to increment index.\n");
    ok(memcmp(buffer, test_indices[1], sizeof(test_indices[1])) == 0, "WinHttpQueryHeaders returned incorrect string.\n");

    ret = WinHttpAddRequestHeaders(request, test_headers[2], -1L, WINHTTP_ADDREQ_FLAG_REPLACE);
    ok(ret == TRUE, "WinHttpAddRequestHeaders failed to add duplicate header.\n");

    index = 0;
    len = sizeof(buffer);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM | WINHTTP_QUERY_FLAG_REQUEST_HEADERS,
                              L"Warning", buffer, &len, &index);
    ok(ret == TRUE, "WinHttpQueryHeaders failed: %lu\n", GetLastError());
    ok(index == 1, "WinHttpQueryHeaders failed to increment index.\n");
    reverse = (memcmp(buffer, test_indices[1], sizeof(test_indices[1])) != 0); /* Win7 returns values in reverse order of adding */
    ok(!memcmp(buffer, test_indices[reverse ? 2 : 1], sizeof(test_indices[reverse ? 2 : 1])),
       "WinHttpQueryHeaders returned incorrect string.\n");

    len = sizeof(buffer);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM | WINHTTP_QUERY_FLAG_REQUEST_HEADERS,
                              L"Warning", buffer, &len, &index);
    ok(ret == TRUE, "WinHttpQueryHeaders failed: %lu\n", GetLastError());
    ok(index == 2, "WinHttpQueryHeaders failed to increment index.\n");
    ok(!memcmp(buffer, test_indices[reverse ? 1 : 2], sizeof(test_indices[reverse ? 1 : 2])),
       "WinHttpQueryHeaders returned incorrect string.\n");

    /* add if new flag */
    ret = WinHttpAddRequestHeaders(request, test_headers[3], -1L, WINHTTP_ADDREQ_FLAG_ADD_IF_NEW);
    ok(ret == FALSE, "WinHttpAddRequestHeaders incorrectly replaced existing header.\n");

    index = 0;
    len = sizeof(buffer);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM | WINHTTP_QUERY_FLAG_REQUEST_HEADERS,
                              L"Warning", buffer, &len, &index);
    ok(ret == TRUE, "WinHttpQueryHeaders failed: %lu\n", GetLastError());
    ok(index == 1, "WinHttpQueryHeaders failed to increment index.\n");
    ok(!memcmp(buffer, test_indices[reverse ? 2 : 1], sizeof(test_indices[reverse ? 2 : 1])),
       "WinHttpQueryHeaders returned incorrect string.\n");

    len = sizeof(buffer);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM | WINHTTP_QUERY_FLAG_REQUEST_HEADERS,
                              L"Warning", buffer, &len, &index);
    ok(ret == TRUE, "WinHttpQueryHeaders failed: %lu\n", GetLastError());
    ok(index == 2, "WinHttpQueryHeaders failed to increment index.\n");
    ok(!memcmp(buffer, test_indices[reverse ? 1 : 2], sizeof(test_indices[reverse ? 1 : 2])),
       "WinHttpQueryHeaders returned incorrect string.\n");

    len = sizeof(buffer);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM | WINHTTP_QUERY_FLAG_REQUEST_HEADERS,
                              L"Warning", buffer, &len, &index);
    ok(ret == FALSE, "WinHttpQueryHeaders succeeded unexpectedly, found third header.\n");

    /* coalesce flag */
    ret = WinHttpAddRequestHeaders(request, test_headers[3], -1L, WINHTTP_ADDREQ_FLAG_COALESCE);
    ok(ret == TRUE, "WinHttpAddRequestHeaders failed with flag WINHTTP_ADDREQ_FLAG_COALESCE.\n");

    index = 0;
    len = sizeof(buffer);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM | WINHTTP_QUERY_FLAG_REQUEST_HEADERS,
                              L"Warning", buffer, &len, &index);
    ok(ret == TRUE, "WinHttpQueryHeaders failed: %lu\n", GetLastError());
    ok(index == 1, "WinHttpQueryHeaders failed to increment index.\n");
    ok(!memcmp(buffer, reverse ? L"test3, test4" : L"test2, test4",
                       reverse ? sizeof(L"test3, test4") : sizeof(L"test2, test4")),
       "WinHttpQueryHeaders returned incorrect string.\n");

    len = sizeof(buffer);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM | WINHTTP_QUERY_FLAG_REQUEST_HEADERS,
                              L"Warning", buffer, &len, &index);
    ok(ret == TRUE, "WinHttpQueryHeaders failed: %lu\n", GetLastError());
    ok(index == 2, "WinHttpQueryHeaders failed to increment index.\n");
    ok(!memcmp(buffer, test_indices[reverse ? 1 : 2], sizeof(test_indices[reverse ? 1 : 2])),
       "WinHttpQueryHeaders returned incorrect string.\n");

    len = sizeof(buffer);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM | WINHTTP_QUERY_FLAG_REQUEST_HEADERS,
                              L"Warning", buffer, &len, &index);
    ok(ret == FALSE, "WinHttpQueryHeaders succeeded unexpectedly, found third header.\n");

    /* coalesce with comma flag */
    ret = WinHttpAddRequestHeaders(request, test_headers[4], -1L, WINHTTP_ADDREQ_FLAG_COALESCE_WITH_COMMA);
    ok(ret == TRUE, "WinHttpAddRequestHeaders failed with flag WINHTTP_ADDREQ_FLAG_COALESCE_WITH_COMMA.\n");

    index = 0;
    len = sizeof(buffer);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM | WINHTTP_QUERY_FLAG_REQUEST_HEADERS,
                              L"Warning", buffer, &len, &index);
    ok(ret == TRUE, "WinHttpQueryHeaders failed: %lu\n", GetLastError());
    ok(index == 1, "WinHttpQueryHeaders failed to increment index.\n");

    ok(!memcmp(buffer, reverse ? L"test3, test4, test5" : L"test2, test4, test5",
                       reverse ? sizeof(L"test3, test4, test5") : sizeof(L"test2, test4, test5")),
        "WinHttpQueryHeaders returned incorrect string.\n");

    len = sizeof(buffer);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM | WINHTTP_QUERY_FLAG_REQUEST_HEADERS,
                              L"Warning", buffer, &len, &index);
    ok(ret == TRUE, "WinHttpQueryHeaders failed: %lu\n", GetLastError());
    ok(index == 2, "WinHttpQueryHeaders failed to increment index.\n");
    ok(!memcmp(buffer, test_indices[reverse ? 1 : 2], sizeof(test_indices[reverse ? 1 : 2])),
       "WinHttpQueryHeaders returned incorrect string.\n");

    len = sizeof(buffer);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM | WINHTTP_QUERY_FLAG_REQUEST_HEADERS,
                              L"Warning", buffer, &len, &index);
    ok(ret == FALSE, "WinHttpQueryHeaders succeeded unexpectedly, found third header.\n");


    /* coalesce with semicolon flag */
    ret = WinHttpAddRequestHeaders(request, test_headers[5], -1L, WINHTTP_ADDREQ_FLAG_COALESCE_WITH_SEMICOLON);
    ok(ret == TRUE, "WinHttpAddRequestHeaders failed with flag WINHTTP_ADDREQ_FLAG_COALESCE_WITH_SEMICOLON.\n");

    index = 0;
    len = sizeof(buffer);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM | WINHTTP_QUERY_FLAG_REQUEST_HEADERS,
                              L"Warning", buffer, &len, &index);
    ok(ret == TRUE, "WinHttpQueryHeaders failed: %lu\n", GetLastError());
    ok(index == 1, "WinHttpQueryHeaders failed to increment index.\n");

    ok(!memcmp(buffer, reverse ? L"test3, test4, test5; test6" : L"test2, test4, test5; test6",
                       reverse ? sizeof(L"test3, test4, test5; test6") : sizeof(L"test2, test4, test5; test6")),
       "WinHttpQueryHeaders returned incorrect string.\n");

    len = sizeof(buffer);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM | WINHTTP_QUERY_FLAG_REQUEST_HEADERS,
                              L"Warning", buffer, &len, &index);
    ok(ret == TRUE, "WinHttpQueryHeaders failed: %lu\n", GetLastError());
    ok(index == 2, "WinHttpQueryHeaders failed to increment index.\n");
    ok(!memcmp(buffer, test_indices[reverse ? 1 : 2], sizeof(test_indices[reverse ? 1 : 2])),
       "WinHttpQueryHeaders returned incorrect string.\n");

    len = sizeof(buffer);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM | WINHTTP_QUERY_FLAG_REQUEST_HEADERS,
                              L"Warning", buffer, &len, &index);
    ok(ret == FALSE, "WinHttpQueryHeaders succeeded unexpectedly, found third header.\n");

    /* add and replace flags */
    ret = WinHttpAddRequestHeaders(request, test_headers[3], -1L, WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
    ok(ret == TRUE, "WinHttpAddRequestHeaders failed with flag WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE.\n");

    index = 0;
    len = sizeof(buffer);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM | WINHTTP_QUERY_FLAG_REQUEST_HEADERS,
                              L"Warning", buffer, &len, &index);
    ok(ret == TRUE, "WinHttpQueryHeaders failed: %lu\n", GetLastError());
    ok(index == 1, "WinHttpQueryHeaders failed to increment index.\n");
    ok(!memcmp(buffer, test_indices[reverse ? 3 : 2], sizeof(test_indices[reverse ? 3 : 2])),
       "WinHttpQueryHeaders returned incorrect string.\n");

    len = sizeof(buffer);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM | WINHTTP_QUERY_FLAG_REQUEST_HEADERS,
                              L"Warning", buffer, &len, &index);
    ok(ret == TRUE, "WinHttpQueryHeaders failed: %lu\n", GetLastError());
    ok(index == 2, "WinHttpQueryHeaders failed to increment index.\n");
    ok(!memcmp(buffer, test_indices[reverse ? 1 : 3], sizeof(test_indices[reverse ? 1 : 3])),
       "WinHttpQueryHeaders returned incorrect string.\n");

    len = sizeof(buffer);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM | WINHTTP_QUERY_FLAG_REQUEST_HEADERS,
                              L"Warning", buffer, &len, &index);
    ok(ret == FALSE, "WinHttpQueryHeaders succeeded unexpectedly, found third header.\n");

    ret = WinHttpAddRequestHeaders(request, test_headers[8], ~0u, WINHTTP_ADDREQ_FLAG_ADD);
    ok(!ret, "WinHttpAddRequestHeaders failed\n");

    ret = WinHttpAddRequestHeaders(request, test_headers[9], ~0u, WINHTTP_ADDREQ_FLAG_ADD);
    ok(ret, "WinHttpAddRequestHeaders failed\n");

    index = 0;
    memset(buffer, 0xff, sizeof(buffer));
    len = sizeof(buffer);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM | WINHTTP_QUERY_FLAG_REQUEST_HEADERS,
                              L"a", buffer, &len, &index);
    ok(ret, "WinHttpQueryHeaders failed: %lu\n", GetLastError());
    ok(!memcmp(buffer, L"", sizeof(L"")), "unexpected result\n");

    ret = WinHttpAddRequestHeaders(request, test_headers[10], ~0u, WINHTTP_ADDREQ_FLAG_ADD);
    ok(!ret, "WinHttpAddRequestHeaders failed\n");

    ret = WinHttpAddRequestHeaders(request, test_headers[11], ~0u, WINHTTP_ADDREQ_FLAG_ADD);
    ok(!ret, "WinHttpAddRequestHeaders failed\n");

    ret = WinHttpAddRequestHeaders(request, test_headers[12], ~0u, WINHTTP_ADDREQ_FLAG_ADD);
    ok(!ret, "WinHttpAddRequestHeaders failed\n");

    ret = WinHttpAddRequestHeaders(request, test_headers[13], ~0u, WINHTTP_ADDREQ_FLAG_ADD);
    ok(ret, "WinHttpAddRequestHeaders failed\n");

    ret = WinHttpAddRequestHeaders(request, test_headers[16], ~0u, WINHTTP_ADDREQ_FLAG_ADD);
    ok(!ret, "adding %s succeeded.\n", debugstr_w(test_headers[16]));

    index = 0;
    buffer[0] = 0;
    len = sizeof(buffer);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM | WINHTTP_QUERY_FLAG_REQUEST_HEADERS,
                              L"field", buffer, &len, &index);
    ok(ret, "WinHttpQueryHeaders failed: %lu\n", GetLastError());
    ok(!memcmp(buffer, L"value ", sizeof(L"value ")) || !memcmp(buffer, L"value", sizeof(L"value")),
       "unexpected result\n");

    SetLastError(0xdeadbeef);
    ret = WinHttpAddRequestHeaders(request, L"Range: bytes=0-773\r\n", 0,
                                   WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
    err = GetLastError();
    ok(!ret, "unexpected success\n");
    ok(err == ERROR_INVALID_PARAMETER, "got %lu\n", err);

    ret = WinHttpAddRequestHeaders(request, L"Range: bytes=0-773\r\n", ~0u,
                                   WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
    ok(ret, "failed to add header: %lu\n", GetLastError());

    index = 0;
    len = sizeof(buffer);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM | WINHTTP_QUERY_FLAG_REQUEST_HEADERS,
                              L"Range", buffer, &len, &index);
    ok(ret, "failed to get range header %lu\n", GetLastError());
    ok(!memcmp(buffer, L"bytes=0-773", sizeof(L"bytes=0-773")), "incorrect string returned\n");
    ok(len == lstrlenW(L"bytes=0-773") * sizeof(WCHAR), "wrong length %lu\n", len);
    ok(index == 1, "wrong index %lu\n", index);
    index = 0;
    len = sizeof(buffer);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM | WINHTTP_QUERY_FLAG_REQUEST_HEADERS,
                              L"name", buffer, &len, &index);
    ok(!ret, "unexpected success\n");

    SetLastError(0xdeadbeef);
    ret = WinHttpAddRequestHeaders(request, test_headers[14], ~0u, WINHTTP_ADDREQ_FLAG_REPLACE);
    err = GetLastError();
    ok(!ret, "unexpected success\n");
    ok(err == ERROR_WINHTTP_HEADER_NOT_FOUND, "got %lu\n", err);

    ret = WinHttpAddRequestHeaders(request, test_headers[14], ~0u, WINHTTP_ADDREQ_FLAG_ADD);
    ok(ret, "got %lu\n", GetLastError());

    index = 0;
    len = sizeof(buffer);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM | WINHTTP_QUERY_FLAG_REQUEST_HEADERS,
                              L"name", buffer, &len, &index);
    ok(ret, "got %lu\n", GetLastError());
    ok(index == 1, "wrong index %lu\n", index);
    ok(!memcmp(buffer, L"value", sizeof(L"value")), "incorrect string\n");

    ret = WinHttpAddRequestHeaders(request, test_headers[15], ~0u, WINHTTP_ADDREQ_FLAG_REPLACE);
    ok(ret, "got %lu\n", GetLastError());

    index = 0;
    len = sizeof(buffer);
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM | WINHTTP_QUERY_FLAG_REQUEST_HEADERS,
                              L"name", buffer, &len, &index);
    err = GetLastError();
    ok(!ret, "unexpected success\n");
    ok(err == ERROR_WINHTTP_HEADER_NOT_FOUND, "got %lu\n", err);

    ret = WinHttpAddRequestHeaders(request, test_headers[14], -1L, 0);
    ok(ret, "got %lu\n", GetLastError());

    index = 0;
    len = sizeof(buffer);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM | WINHTTP_QUERY_FLAG_REQUEST_HEADERS,
                              L"name", buffer, &len, &index);
    ok(ret, "got %lu\n", GetLastError());
    ok(index == 1, "wrong index %lu\n", index);
    ok(!memcmp(buffer, L"value", sizeof(L"value")), "incorrect string\n");

    ret = WinHttpCloseHandle(request);
    ok(ret == TRUE, "WinHttpCloseHandle failed on closing request, got %d.\n", ret);
 done:
    ret = WinHttpCloseHandle(connection);
    ok(ret == TRUE, "WinHttpCloseHandle failed on closing connection, got %d.\n", ret);
    ret = WinHttpCloseHandle(session);
    ok(ret == TRUE, "WinHttpCloseHandle failed on closing session, got %d.\n", ret);

}

static void CALLBACK cert_error(HINTERNET handle, DWORD_PTR ctx, DWORD status, LPVOID buf, DWORD len)
{
    DWORD flags = *(DWORD *)buf;

    if (!flags)
    {
        trace("WINHTTP_CALLBACK_STATUS_FLAG_SECURITY_CHANNEL_ERROR\n");
        return;
    }
#define X(x) if (flags & x) trace("%s\n", #x);
    X(WINHTTP_CALLBACK_STATUS_FLAG_CERT_REV_FAILED)
    X(WINHTTP_CALLBACK_STATUS_FLAG_INVALID_CERT)
    X(WINHTTP_CALLBACK_STATUS_FLAG_CERT_REVOKED)
    X(WINHTTP_CALLBACK_STATUS_FLAG_INVALID_CA)
    X(WINHTTP_CALLBACK_STATUS_FLAG_CERT_CN_INVALID)
    X(WINHTTP_CALLBACK_STATUS_FLAG_CERT_DATE_INVALID)
    X(WINHTTP_CALLBACK_STATUS_FLAG_CERT_WRONG_USAGE)
#undef X
}

static void test_secure_connection(void)
{
    static const char data_start[] = "<!DOCTYPE html PUBLIC";
    HINTERNET ses, con, req;
    DWORD size, status, policy, bitness, read_size, err, available_size, protocols, flags;
    BOOL ret;
    CERT_CONTEXT *cert;
    WINHTTP_CERTIFICATE_INFO info;
    WINHTTP_SECURITY_INFO secinfo;
    PCCERT_CHAIN_CONTEXT chain;
    CERT_CHAIN_POLICY_PARA chain_policy = { .cbSize = sizeof(chain_policy) };
    CERT_CHAIN_POLICY_STATUS policy_status = { .cbSize = sizeof(policy_status) };
    SecPkgContext_Bindings *cbt;
    char buffer[32];
    const char *ptr;

    ses = WinHttpOpen(L"winetest", 0, NULL, NULL, 0);
    ok(ses != NULL, "failed to open session %lu\n", GetLastError());

    policy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    ret = WinHttpSetOption(ses, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy));
    ok(ret, "failed to set redirect policy %lu\n", GetLastError());

    protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
    ret = WinHttpSetOption(ses, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));
    err = GetLastError();
    ok(ret, "failed to set protocols %lu\n", err);

    con = WinHttpConnect(ses, L"test.winehq.org", 443, 0);
    ok(con != NULL, "failed to open a connection %lu\n", GetLastError());

    SetLastError( 0xdeadbeef );
    protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
    ret = WinHttpSetOption(con, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));
    err = GetLastError();
    ok(!ret, "unexpected success\n");
    ok(err == ERROR_WINHTTP_INCORRECT_HANDLE_TYPE, "got %lu\n", err);

    /* try without setting WINHTTP_FLAG_SECURE */
    req = WinHttpOpenRequest(con, NULL, NULL, NULL, NULL, NULL, 0);
    ok(req != NULL, "failed to open a request %lu\n", GetLastError());

    ret = WinHttpSetOption(req, WINHTTP_OPTION_CLIENT_CERT_CONTEXT, WINHTTP_NO_CLIENT_CERT_CONTEXT, 0);
    err = GetLastError();
    ok(!ret, "unexpected success\n");
    ok(err == ERROR_WINHTTP_INCORRECT_HANDLE_STATE, "setting client cert context returned %lu\n", err);

    ret = WinHttpSendRequest(req, NULL, 0, NULL, 0, 0, 0);
    err = GetLastError();
    if (!ret && (err == ERROR_WINHTTP_CANNOT_CONNECT || err == ERROR_WINHTTP_TIMEOUT))
    {
        skip("Connection failed, skipping.\n");
        goto cleanup;
    }
    ok(ret, "failed to send request %lu\n", GetLastError());

    ret = WinHttpReceiveResponse(req, NULL);
    ok(ret, "failed to receive response %lu\n", GetLastError());

    status = 0xdeadbeef;
    size = sizeof(status);
    ret = WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER, NULL, &status, &size, NULL);
    ok(ret, "header query failed %lu\n", GetLastError());
    ok(status == HTTP_STATUS_BAD_REQUEST, "got %lu\n", status);

    WinHttpCloseHandle(req);

    size = sizeof(chain);
    chain = (void *)0xdeadbeef;
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryOption(ses, WINHTTP_OPTION_SERVER_CERT_CHAIN_CONTEXT, &chain, &size);
    ok(!ret, "unexpected success.\n");
    todo_wine ok(GetLastError() == ERROR_WINHTTP_INCORRECT_HANDLE_TYPE, "got error %lu.\n", GetLastError());
    ok(chain == (void *)0xdeadbeef, "got %p.\n", chain);

    req = WinHttpOpenRequest(con, NULL, NULL, NULL, NULL, NULL, WINHTTP_FLAG_SECURE);
    ok(req != NULL, "failed to open a request %lu\n", GetLastError());

    size = sizeof(chain);
    chain = (void *)0xdeadbeef;
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_SERVER_CERT_CHAIN_CONTEXT, &chain, &size);
    ok(!ret, "unexpected success.\n");
    ok(GetLastError() == ERROR_WINHTTP_INCORRECT_HANDLE_STATE, "got error %lu.\n", GetLastError());
    ok(!chain, "got %p.\n", chain);

    flags = 0xdeadbeef;
    size = sizeof(flags);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_SECURITY_FLAGS, &flags, &size);
    ok(ret, "failed to query security flags %lu\n", GetLastError());
    ok(!flags, "got %#lx\n", flags);

    flags = SECURITY_FLAG_IGNORE_CERT_WRONG_USAGE;
    ret = WinHttpSetOption(req, WINHTTP_OPTION_SECURITY_FLAGS, &flags, sizeof(flags));
    ok(ret, "failed to set security flags %lu\n", GetLastError());

    flags = SECURITY_FLAG_SECURE;
    ret = WinHttpSetOption(req, WINHTTP_OPTION_SECURITY_FLAGS, &flags, sizeof(flags));
    ok(!ret, "success\n");

    flags = SECURITY_FLAG_STRENGTH_STRONG;
    ret = WinHttpSetOption(req, WINHTTP_OPTION_SECURITY_FLAGS, &flags, sizeof(flags));
    ok(!ret, "success\n");

    flags = SECURITY_FLAG_IGNORE_UNKNOWN_CA | SECURITY_FLAG_IGNORE_CERT_DATE_INVALID |
            SECURITY_FLAG_IGNORE_CERT_CN_INVALID;
    ret = WinHttpSetOption(req, WINHTTP_OPTION_SECURITY_FLAGS, &flags, sizeof(flags));
    ok(ret, "failed to set security flags %lu\n", GetLastError());

    flags = 0;
    ret = WinHttpSetOption(req, WINHTTP_OPTION_SECURITY_FLAGS, &flags, sizeof(flags));
    ok(ret, "failed to set security flags %lu\n", GetLastError());

    ret = WinHttpSetOption(req, WINHTTP_OPTION_CLIENT_CERT_CONTEXT, WINHTTP_NO_CLIENT_CERT_CONTEXT, 0);
    err = GetLastError();
    ok(ret, "failed to set client cert context %lu\n", err);

    WinHttpSetStatusCallback(req, cert_error, WINHTTP_CALLBACK_STATUS_SECURE_FAILURE, 0);

    ret = WinHttpSendRequest(req, NULL, 0, NULL, 0, 0, 0);
    err = GetLastError();
    if (!ret && (err == ERROR_WINHTTP_SECURE_FAILURE || err == ERROR_WINHTTP_CANNOT_CONNECT ||
                 err == ERROR_WINHTTP_TIMEOUT || err == SEC_E_ILLEGAL_MESSAGE))
    {
        skip("secure connection failed, skipping remaining secure tests\n");
        goto cleanup;
    }
    ok(ret, "failed to send request %lu\n", GetLastError());

    size = sizeof(chain);
    chain = (void *)0xdeadbeef;
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_SERVER_CERT_CHAIN_CONTEXT, &chain, &size);
    ok(ret, "got error %lu.\n", GetLastError());
    ok(chain && chain != (void *)0xdeadbeef, "got %p.\n", chain);
    ret = CertVerifyCertificateChainPolicy(CERT_CHAIN_POLICY_SSL, chain, &chain_policy, &policy_status);
    ok(ret, "got error %lu.\n", GetLastError());
    ok(!chain->TrustStatus.dwErrorStatus, "got %#lx.\n", chain->TrustStatus.dwErrorStatus);
    ok(!policy_status.dwError, "got %#lx.\n", policy_status.dwError);
    CertFreeCertificateChain(chain);

    size = sizeof(cert);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_SERVER_CERT_CONTEXT, &cert, &size );
    ok(ret, "failed to retrieve certificate context %lu\n", GetLastError());
    if (ret) CertFreeCertificateContext(cert);

    size = sizeof(bitness);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_SECURITY_KEY_BITNESS, &bitness, &size );
    ok(ret, "failed to retrieve key bitness %lu\n", GetLastError());

    size = sizeof(info);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_SECURITY_CERTIFICATE_STRUCT, &info, &size );
    ok(ret, "failed to retrieve certificate info %lu\n", GetLastError());

    if (ret)
    {
        trace("lpszSubjectInfo %s\n", wine_dbgstr_w(info.lpszSubjectInfo));
        trace("lpszIssuerInfo %s\n", wine_dbgstr_w(info.lpszIssuerInfo));
        trace("lpszProtocolName %s\n", wine_dbgstr_w(info.lpszProtocolName));
        trace("lpszSignatureAlgName %s\n", wine_dbgstr_w(info.lpszSignatureAlgName));
        trace("lpszEncryptionAlgName %s\n", wine_dbgstr_w(info.lpszEncryptionAlgName));
        trace("dwKeySize %lu\n", info.dwKeySize);
        LocalFree( info.lpszSubjectInfo );
        LocalFree( info.lpszIssuerInfo );
    }

    size = sizeof(secinfo);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_SECURITY_INFO, &secinfo, &size);
    ok(ret || broken(!ret && GetLastError() == ERROR_INVALID_PARAMETER) /* win10 <= 1909 */, "got %lu\n", GetLastError());
    if (ret)
    {
        ok(secinfo.ConnectionInfo.dwProtocol == SP_PROT_TLS1_2_CLIENT, "got %lu\n", secinfo.ConnectionInfo.dwProtocol);
        ok(secinfo.ConnectionInfo.dwCipherStrength == info.dwKeySize, "got %lu\n", secinfo.ConnectionInfo.dwCipherStrength);
    }

    size = 0;
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_SERVER_CBT, NULL, &size);
    ok(!ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER, "got %d %lu\n", ret, GetLastError());

    cbt = calloc( 1, size );
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_SERVER_CBT, cbt, &size);
    ok(ret, "got %lu\n", GetLastError());
    ok(cbt->BindingsLength > sizeof(*cbt->Bindings) + sizeof("tls-server-end-point:"), "got %lu\n", cbt->BindingsLength);
    ok(!!cbt->Bindings, "bindings not set\n");
    ok(!cbt->Bindings->dwInitiatorAddrType, "got %lu\n", cbt->Bindings->dwInitiatorAddrType);
    ok(!cbt->Bindings->cbInitiatorLength, "got %lu\n", cbt->Bindings->cbInitiatorLength);
    ok(!cbt->Bindings->dwInitiatorOffset, "got %lu\n", cbt->Bindings->dwInitiatorOffset);
    ok(!cbt->Bindings->dwAcceptorAddrType, "got %lu\n", cbt->Bindings->dwAcceptorAddrType);
    ok(!cbt->Bindings->cbAcceptorLength, "got %lu\n", cbt->Bindings->cbAcceptorLength);
    ok(!cbt->Bindings->dwAcceptorOffset, "got %lu\n", cbt->Bindings->dwAcceptorOffset);
    ok(cbt->Bindings->cbApplicationDataLength > sizeof("tls-server-end-point:"), "got %lu\n",
       cbt->Bindings->cbApplicationDataLength);
    ok(cbt->Bindings->dwApplicationDataOffset, "data offset not set\n");
    ptr = (const char *)cbt->Bindings + cbt->Bindings->dwApplicationDataOffset;
    ok(!memcmp(ptr, "tls-server-end-point:", sizeof("tls-server-end-point:") - 1),
       "got %s\n", wine_dbgstr_an(ptr, cbt->Bindings->cbApplicationDataLength));
    free( cbt );

    ret = WinHttpReceiveResponse(req, NULL);
    if (!ret && GetLastError() == ERROR_WINHTTP_CONNECTION_ERROR)
    {
        skip("connection error, skipping remaining secure tests\n");
        goto cleanup;
    }
    ok(ret, "failed to receive response %lu\n", GetLastError());

    available_size = 0;
    ret = WinHttpQueryDataAvailable(req, &available_size);
    ok(ret, "failed to query available data %lu\n", GetLastError());
    ok(available_size > 2014, "available_size = %lu\n", available_size);

    status = 0xdeadbeef;
    size = sizeof(status);
    ret = WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL, &status, &size, NULL);
    ok(ret, "failed unexpectedly %lu\n", GetLastError());
    ok(status == HTTP_STATUS_OK, "request failed unexpectedly %lu\n", status);

    size = 0;
    ret = WinHttpQueryHeaders(req, WINHTTP_QUERY_RAW_HEADERS_CRLF, NULL, NULL, &size, NULL);
    ok(!ret, "succeeded unexpectedly\n");

    read_size = 0;
    for (;;)
    {
        size = 0;
        ret = WinHttpReadData(req, buffer, sizeof(buffer), &size);
        ok(ret == TRUE, "WinHttpReadData failed: %lu\n", GetLastError());
        if (!size) break;
        read_size += size;

        if (read_size <= 32)
            ok(!memcmp(buffer, data_start, sizeof(data_start)-1), "not expected: %.32s\n", buffer);
    }
    ok(read_size >= available_size, "read_size = %lu, available_size = %lu\n", read_size, available_size);

    size = sizeof(cert);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_SERVER_CERT_CONTEXT, &cert, &size);
    ok(ret, "failed to retrieve certificate context %lu\n", GetLastError());
    if (ret) CertFreeCertificateContext(cert);

cleanup:
    WinHttpCloseHandle(req);
    WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
}

static void test_request_parameter_defaults(void)
{
    HINTERNET ses, con, req;
    DWORD size, status, error;
    WCHAR *version;
    ULONG64 val64;
    BOOL ret;

    ses = WinHttpOpen(L"winetest", 0, NULL, NULL, 0);
    ok(ses != NULL, "failed to open session %lu\n", GetLastError());

    con = WinHttpConnect(ses, L"test.winehq.org", 0, 0);
    ok(con != NULL, "failed to open a connection %lu\n", GetLastError());

    req = WinHttpOpenRequest(con, NULL, NULL, NULL, NULL, NULL, 0);
    ok(req != NULL, "failed to open a request %lu\n", GetLastError());

    ret = WinHttpSendRequest(req, NULL, 0, NULL, 0, 0, 0);
    error = GetLastError();
    if (!ret && (error == ERROR_WINHTTP_CANNOT_CONNECT || error == ERROR_WINHTTP_TIMEOUT))
    {
        skip("connection failed, skipping\n");
        goto done;
    }
    ok(ret, "failed to send request %lu\n", GetLastError());

    ret = WinHttpReceiveResponse(req, NULL);
    ok(ret, "failed to receive response %lu\n", GetLastError());

    status = 0xdeadbeef;
    size = sizeof(status);
    ret = WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL, &status, &size, NULL);
    ok(ret, "failed unexpectedly %lu\n", GetLastError());
    ok(status == HTTP_STATUS_OK, "request failed unexpectedly %lu\n", status);

    val64 = 0xdeadbeeffeedcafe;
    size = sizeof(val64) * 2;
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER64, NULL, &val64, &size, NULL);
    error = GetLastError();
    ok(!ret, "succeeded unexpectedly\n");
    ok(size == sizeof(val64) * 2, "got %#lx.\n", size);
    ok(error == ERROR_WINHTTP_INVALID_QUERY_REQUEST, "got %lu.\n", error);
    ok(val64 == 0xdeadbeeffeedcafe, "got %#I64x.\n", val64);

    WinHttpCloseHandle(req);

    req = WinHttpOpenRequest(con, L"", L"", L"", NULL, NULL, 0);
    ok(req != NULL, "failed to open a request %lu\n", GetLastError());

    ret = WinHttpSendRequest(req, NULL, 0, NULL, 0, 0, 0);
    error = GetLastError();
    if (!ret && (error == ERROR_WINHTTP_CANNOT_CONNECT || error == ERROR_WINHTTP_TIMEOUT))
    {
        skip("connection failed, skipping\n");
        goto done;
    }
    ok(ret, "failed to send request %lu\n", GetLastError());

    ret = WinHttpReceiveResponse(req, NULL);
    ok(ret, "failed to receive response %lu\n", GetLastError());

    size = 0;
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryHeaders(req, WINHTTP_QUERY_VERSION, NULL, NULL, &size, NULL);
    error = GetLastError();
    ok(!ret, "succeeded unexpectedly\n");
    ok(error == ERROR_INSUFFICIENT_BUFFER, "expected ERROR_INSUFFICIENT_BUFFER, got %lu\n", error);

    version = HeapAlloc(GetProcessHeap(), 0, size);
    ret = WinHttpQueryHeaders(req, WINHTTP_QUERY_VERSION, NULL, version, &size, NULL);
    ok(ret, "failed unexpectedly %lu\n", GetLastError());
    ok(lstrlenW(version) == size / sizeof(WCHAR), "unexpected size %lu\n", size);
    HeapFree(GetProcessHeap(), 0, version);

    status = 0xdeadbeef;
    size = sizeof(status);
    ret = WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL, &status, &size, NULL);
    ok(ret, "failed unexpectedly %lu\n", GetLastError());
    ok(status == HTTP_STATUS_OK, "request failed unexpectedly %lu\n", status);

done:
    WinHttpCloseHandle(req);
    WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
}

static const WCHAR Connections[] = {
    'S','o','f','t','w','a','r','e','\\',
    'M','i','c','r','o','s','o','f','t','\\',
    'W','i','n','d','o','w','s','\\',
    'C','u','r','r','e','n','t','V','e','r','s','i','o','n','\\',
    'I','n','t','e','r','n','e','t',' ','S','e','t','t','i','n','g','s','\\',
    'C','o','n','n','e','c','t','i','o','n','s',0 };
static const WCHAR WinHttpSettings[] = {
    'W','i','n','H','t','t','p','S','e','t','t','i','n','g','s',0 };

static DWORD get_default_proxy_reg_value( BYTE *buf, DWORD len, DWORD *type )
{
    LONG l;
    HKEY key;
    DWORD ret = 0;

    l = RegOpenKeyExW( HKEY_LOCAL_MACHINE, Connections, 0, KEY_READ, &key );
    if (!l)
    {
        DWORD size = 0;

        l = RegQueryValueExW( key, WinHttpSettings, NULL, type, NULL, &size );
        if (!l)
        {
            if (size <= len)
                l = RegQueryValueExW( key, WinHttpSettings, NULL, type, buf,
                    &size );
            if (!l)
                ret = size;
        }
        RegCloseKey( key );
    }
    return ret;
}

static void set_proxy( REGSAM access, BYTE *buf, DWORD len, DWORD type )
{
    HKEY hkey;
    if (!RegCreateKeyExW( HKEY_LOCAL_MACHINE, Connections, 0, NULL, 0, access, NULL, &hkey, NULL ))
    {
        if (len) RegSetValueExW( hkey, WinHttpSettings, 0, type, buf, len );
        else RegDeleteValueW( hkey, WinHttpSettings );
        RegCloseKey( hkey );
    }
}

static void set_default_proxy_reg_value( BYTE *buf, DWORD len, DWORD type )
{
    BOOL wow64;
    IsWow64Process( GetCurrentProcess(), &wow64 );
    if (sizeof(void *) > sizeof(int) || wow64)
    {
        set_proxy( KEY_WRITE|KEY_WOW64_64KEY, buf, len, type );
        set_proxy( KEY_WRITE|KEY_WOW64_32KEY, buf, len, type );
    }
    else
        set_proxy( KEY_WRITE, buf, len, type );
}

static void test_set_default_proxy_config(void)
{
    static WCHAR wideString[] = { 0x226f, 0x575b, 0 };
    static WCHAR normalString[] = { 'f','o','o',0 };
    DWORD type, len;
    BYTE *saved_proxy_settings = NULL;
    WINHTTP_PROXY_INFO info;
    BOOL ret;

    /* FIXME: it would be simpler to read the current settings using
     * WinHttpGetDefaultProxyConfiguration and save them using
     * WinHttpSetDefaultProxyConfiguration, but they appear to have a bug.
     *
     * If a proxy is configured in the registry, e.g. via 'proxcfg -p "foo"',
     * the access type reported by WinHttpGetDefaultProxyConfiguration is 1,
     * WINHTTP_ACCESS_TYPE_NO_PROXY, whereas it should be
     * WINHTTP_ACCESS_TYPE_NAMED_PROXY.
     * If WinHttpSetDefaultProxyConfiguration is called with dwAccessType = 1,
     * the lpszProxy and lpszProxyBypass values are ignored.
     * Thus, if a proxy is set with proxycfg, then calling
     * WinHttpGetDefaultProxyConfiguration followed by
     * WinHttpSetDefaultProxyConfiguration results in the proxy settings
     * getting deleted from the registry.
     *
     * Instead I read the current registry value and restore it directly.
     */
    len = get_default_proxy_reg_value( NULL, 0, &type );
    if (len)
    {
        saved_proxy_settings = HeapAlloc( GetProcessHeap(), 0, len );
        len = get_default_proxy_reg_value( saved_proxy_settings, len, &type );
    }

    if (0)
    {
        /* Crashes on Vista and higher */
        SetLastError(0xdeadbeef);
        ret = WinHttpSetDefaultProxyConfiguration(NULL);
        ok(!ret && GetLastError() == ERROR_INVALID_PARAMETER,
            "expected ERROR_INVALID_PARAMETER, got %lu\n", GetLastError());
    }

    /* test with invalid access type */
    info.dwAccessType = 0xdeadbeef;
    info.lpszProxy = info.lpszProxyBypass = NULL;
    SetLastError(0xdeadbeef);
    ret = WinHttpSetDefaultProxyConfiguration(&info);
    ok(!ret && GetLastError() == ERROR_INVALID_PARAMETER,
        "expected ERROR_INVALID_PARAMETER, got %lu\n", GetLastError());

    /* at a minimum, the proxy server must be set */
    info.dwAccessType = WINHTTP_ACCESS_TYPE_NAMED_PROXY;
    info.lpszProxy = info.lpszProxyBypass = NULL;
    SetLastError(0xdeadbeef);
    ret = WinHttpSetDefaultProxyConfiguration(&info);
    ok(!ret && GetLastError() == ERROR_INVALID_PARAMETER,
        "expected ERROR_INVALID_PARAMETER, got %lu\n", GetLastError());
    info.lpszProxyBypass = normalString;
    SetLastError(0xdeadbeef);
    ret = WinHttpSetDefaultProxyConfiguration(&info);
    ok(!ret && GetLastError() == ERROR_INVALID_PARAMETER,
        "expected ERROR_INVALID_PARAMETER, got %lu\n", GetLastError());

    /* the proxy server can't have wide characters */
    info.lpszProxy = wideString;
    SetLastError(0xdeadbeef);
    ret = WinHttpSetDefaultProxyConfiguration(&info);
    if (!ret && GetLastError() == ERROR_ACCESS_DENIED)
        skip("couldn't set default proxy configuration: access denied\n");
    else
        ok((!ret && GetLastError() == ERROR_INVALID_PARAMETER) ||
           broken(ret), /* Earlier winhttp versions on W2K/XP */
           "expected ERROR_INVALID_PARAMETER, got %lu\n", GetLastError());

    info.lpszProxy = normalString;
    SetLastError(0xdeadbeef);
    ret = WinHttpSetDefaultProxyConfiguration(&info);
    if (!ret && GetLastError() == ERROR_ACCESS_DENIED)
        skip("couldn't set default proxy configuration: access denied\n");
    else
    {
        ok(ret, "WinHttpSetDefaultProxyConfiguration failed: %lu\n", GetLastError());
        ok(GetLastError() == ERROR_SUCCESS, "got %lu\n", GetLastError());
    }
    set_default_proxy_reg_value( saved_proxy_settings, len, type );
}

static void test_timeouts(void)
{
    BOOL ret;
    DWORD value, size;
    HINTERNET ses, req, con;

    ses = WinHttpOpen(L"winetest", 0, NULL, NULL, 0);
    ok(ses != NULL, "failed to open session %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = WinHttpSetTimeouts(ses, -2, 0, 0, 0);
    ok(!ret && GetLastError() == ERROR_INVALID_PARAMETER,
       "expected ERROR_INVALID_PARAMETER, got %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = WinHttpSetTimeouts(ses, 0, -2, 0, 0);
    ok(!ret && GetLastError() == ERROR_INVALID_PARAMETER,
       "expected ERROR_INVALID_PARAMETER, got %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = WinHttpSetTimeouts(ses, 0, 0, -2, 0);
    ok(!ret && GetLastError() == ERROR_INVALID_PARAMETER,
       "expected ERROR_INVALID_PARAMETER, got %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = WinHttpSetTimeouts(ses, 0, 0, 0, -2);
    ok(!ret && GetLastError() == ERROR_INVALID_PARAMETER,
       "expected ERROR_INVALID_PARAMETER, got %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = WinHttpSetTimeouts(ses, -1, -1, -1, -1);
    ok(ret, "%lu\n", GetLastError());
    ok(GetLastError() == ERROR_SUCCESS, "got %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = WinHttpSetTimeouts(ses, 0, 0, 0, 0);
    ok(ret, "%lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = WinHttpSetTimeouts(ses, 0x0123, 0x4567, 0x89ab, 0xcdef);
    ok(ret, "%lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(ses, WINHTTP_OPTION_RESOLVE_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0x0123, "Expected 0x0123, got %lu\n", value);

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(ses, WINHTTP_OPTION_CONNECT_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0x4567, "Expected 0x4567, got %lu\n", value);

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(ses, WINHTTP_OPTION_SEND_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0x89ab, "Expected 0x89ab, got %lu\n", value);

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(ses, WINHTTP_OPTION_RECEIVE_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0xcdef, "Expected 0xcdef, got %lu\n", value);

    SetLastError(0xdeadbeef);
    value = 0;
    ret = WinHttpSetOption(ses, WINHTTP_OPTION_RESOLVE_TIMEOUT, &value, sizeof(value));
    ok(ret, "%lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(ses, WINHTTP_OPTION_RESOLVE_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0, "Expected 0, got %lu\n", value);

    SetLastError(0xdeadbeef);
    value = 0;
    ret = WinHttpSetOption(ses, WINHTTP_OPTION_CONNECT_TIMEOUT, &value, sizeof(value));
    ok(ret, "%lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(ses, WINHTTP_OPTION_CONNECT_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0, "Expected 0, got %lu\n", value);

    SetLastError(0xdeadbeef);
    value = 0;
    ret = WinHttpSetOption(ses, WINHTTP_OPTION_SEND_TIMEOUT, &value, sizeof(value));
    ok(ret, "%lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(ses, WINHTTP_OPTION_SEND_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0, "Expected 0, got %lu\n", value);

    SetLastError(0xdeadbeef);
    value = 0;
    ret = WinHttpSetOption(ses, WINHTTP_OPTION_RECEIVE_TIMEOUT, &value, sizeof(value));
    ok(ret, "%lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(ses, WINHTTP_OPTION_RECEIVE_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0, "Expected 0, got %lu\n", value);

    SetLastError(0xdeadbeef);
    value = 0xbeefdead;
    ret = WinHttpSetOption(ses, WINHTTP_OPTION_RESOLVE_TIMEOUT, &value, sizeof(value));
    ok(ret, "%lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(ses, WINHTTP_OPTION_RESOLVE_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0xbeefdead, "Expected 0xbeefdead, got %lu\n", value);

    SetLastError(0xdeadbeef);
    value = 0xbeefdead;
    ret = WinHttpSetOption(ses, WINHTTP_OPTION_CONNECT_TIMEOUT, &value, sizeof(value));
    ok(ret, "%lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(ses, WINHTTP_OPTION_CONNECT_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0xbeefdead, "Expected 0xbeefdead, got %lu\n", value);

    SetLastError(0xdeadbeef);
    value = 0xbeefdead;
    ret = WinHttpSetOption(ses, WINHTTP_OPTION_SEND_TIMEOUT, &value, sizeof(value));
    ok(ret, "%lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(ses, WINHTTP_OPTION_SEND_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0xbeefdead, "Expected 0xbeefdead, got %lu\n", value);

    SetLastError(0xdeadbeef);
    value = 0xbeefdead;
    ret = WinHttpSetOption(ses, WINHTTP_OPTION_RECEIVE_TIMEOUT, &value, sizeof(value));
    ok(ret, "%lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(ses, WINHTTP_OPTION_RECEIVE_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0xbeefdead, "Expected 0xbeefdead, got %lu\n", value);

    con = WinHttpConnect(ses, L"test.winehq.org", 0, 0);
    ok(con != NULL, "failed to open a connection %lu\n", GetLastError());

    /* Timeout values should match the last one set for session */
    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(con, WINHTTP_OPTION_RESOLVE_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0xbeefdead, "Expected 0xbeefdead, got %lu\n", value);

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(con, WINHTTP_OPTION_CONNECT_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0xbeefdead, "Expected 0xbeefdead, got %lu\n", value);

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(con, WINHTTP_OPTION_SEND_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0xbeefdead, "Expected 0xbeefdead, got %lu\n", value);

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(con, WINHTTP_OPTION_RECEIVE_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0xbeefdead, "Expected 0xbeefdead, got %lu\n", value);

    SetLastError(0xdeadbeef);
    ret = WinHttpSetTimeouts(con, -2, 0, 0, 0);
    ok(!ret && GetLastError() == ERROR_INVALID_PARAMETER,
       "expected ERROR_INVALID_PARAMETER, got %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = WinHttpSetTimeouts(con, 0, -2, 0, 0);
    ok(!ret && GetLastError() == ERROR_INVALID_PARAMETER,
       "expected ERROR_INVALID_PARAMETER, got %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = WinHttpSetTimeouts(con, 0, 0, -2, 0);
    ok(!ret && GetLastError() == ERROR_INVALID_PARAMETER,
       "expected ERROR_INVALID_PARAMETER, got %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = WinHttpSetTimeouts(con, 0, 0, 0, -2);
    ok(!ret && GetLastError() == ERROR_INVALID_PARAMETER,
       "expected ERROR_INVALID_PARAMETER, got %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = WinHttpSetTimeouts(con, -1, -1, -1, -1);
    ok(!ret && GetLastError() == ERROR_WINHTTP_INCORRECT_HANDLE_TYPE,
       "expected ERROR_WINHTTP_INVALID_TYPE, got %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = WinHttpSetTimeouts(con, 0, 0, 0, 0);
    ok(!ret && GetLastError() == ERROR_WINHTTP_INCORRECT_HANDLE_TYPE,
       "expected ERROR_WINHTTP_INVALID_TYPE, got %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    value = 0;
    ret = WinHttpSetOption(con, WINHTTP_OPTION_RESOLVE_TIMEOUT, &value, sizeof(value));
    ok(!ret && GetLastError() == ERROR_WINHTTP_INCORRECT_HANDLE_TYPE,
       "expected ERROR_WINHTTP_INVALID_TYPE, got %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    value = 0;
    ret = WinHttpSetOption(con, WINHTTP_OPTION_CONNECT_TIMEOUT, &value, sizeof(value));
    ok(!ret && GetLastError() == ERROR_WINHTTP_INCORRECT_HANDLE_TYPE,
       "expected ERROR_WINHTTP_INVALID_TYPE, got %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    value = 0;
    ret = WinHttpSetOption(con, WINHTTP_OPTION_SEND_TIMEOUT, &value, sizeof(value));
    ok(!ret && GetLastError() == ERROR_WINHTTP_INCORRECT_HANDLE_TYPE,
       "expected ERROR_WINHTTP_INVALID_TYPE, got %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    value = 0;
    ret = WinHttpSetOption(con, WINHTTP_OPTION_RECEIVE_TIMEOUT, &value, sizeof(value));
    ok(!ret && GetLastError() == ERROR_WINHTTP_INCORRECT_HANDLE_TYPE,
       "expected ERROR_WINHTTP_INVALID_TYPE, got %lu\n", GetLastError());

    /* Changing timeout values for session should affect the values for connection */
    SetLastError(0xdeadbeef);
    value = 0xdead;
    ret = WinHttpSetOption(ses, WINHTTP_OPTION_RESOLVE_TIMEOUT, &value, sizeof(value));
    ok(ret, "%lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(con, WINHTTP_OPTION_RESOLVE_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0xdead, "Expected 0xdead, got %lu\n", value);

    SetLastError(0xdeadbeef);
    value = 0xdead;
    ret = WinHttpSetOption(ses, WINHTTP_OPTION_CONNECT_TIMEOUT, &value, sizeof(value));
    ok(ret, "%lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(con, WINHTTP_OPTION_CONNECT_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0xdead, "Expected 0xdead, got %lu\n", value);

    SetLastError(0xdeadbeef);
    value = 0xdead;
    ret = WinHttpSetOption(ses, WINHTTP_OPTION_SEND_TIMEOUT, &value, sizeof(value));
    ok(ret, "%lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(con, WINHTTP_OPTION_SEND_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0xdead, "Expected 0xdead, got %lu\n", value);

    SetLastError(0xdeadbeef);
    value = 0xdead;
    ret = WinHttpSetOption(ses, WINHTTP_OPTION_RECEIVE_TIMEOUT, &value, sizeof(value));
    ok(ret, "%lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(con, WINHTTP_OPTION_RECEIVE_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0xdead, "Expected 0xdead, got %lu\n", value);

    req = WinHttpOpenRequest(con, NULL, NULL, NULL, NULL, NULL, 0);
    ok(req != NULL, "failed to open a request %lu\n", GetLastError());

    /* Timeout values should match the last one set for session */
    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_RESOLVE_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0xdead, "Expected 0xdead, got %lu\n", value);

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_CONNECT_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0xdead, "Expected 0xdead, got %lu\n", value);

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_SEND_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0xdead, "Expected 0xdead, got %lu\n", value);

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_RECEIVE_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0xdead, "Expected 0xdead, got %lu\n", value);

    SetLastError(0xdeadbeef);
    ret = WinHttpSetTimeouts(req, -2, 0, 0, 0);
    ok(!ret && GetLastError() == ERROR_INVALID_PARAMETER,
       "expected ERROR_INVALID_PARAMETER, got %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = WinHttpSetTimeouts(req, 0, -2, 0, 0);
    ok(!ret && GetLastError() == ERROR_INVALID_PARAMETER,
       "expected ERROR_INVALID_PARAMETER, got %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = WinHttpSetTimeouts(req, 0, 0, -2, 0);
    ok(!ret && GetLastError() == ERROR_INVALID_PARAMETER,
       "expected ERROR_INVALID_PARAMETER, got %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = WinHttpSetTimeouts(req, 0, 0, 0, -2);
    ok(!ret && GetLastError() == ERROR_INVALID_PARAMETER,
       "expected ERROR_INVALID_PARAMETER, got %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = WinHttpSetTimeouts(req, -1, -1, -1, -1);
    ok(ret, "%lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = WinHttpSetTimeouts(req, 0, 0, 0, 0);
    ok(ret, "%lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = WinHttpSetTimeouts(req, 0xcdef, 0x89ab, 0x4567, 0x0123);
    ok(ret, "%lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_RESOLVE_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0xcdef, "Expected 0xcdef, got %lu\n", value);

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_CONNECT_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0x89ab, "Expected 0x89ab, got %lu\n", value);

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_SEND_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0x4567, "Expected 0x4567, got %lu\n", value);

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_RECEIVE_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0x0123, "Expected 0x0123, got %lu\n", value);

    SetLastError(0xdeadbeef);
    value = 0;
    ret = WinHttpSetOption(req, WINHTTP_OPTION_RESOLVE_TIMEOUT, &value, sizeof(value));
    ok(ret, "%lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_RESOLVE_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0, "Expected 0, got %lu\n", value);

    SetLastError(0xdeadbeef);
    value = 0;
    ret = WinHttpSetOption(req, WINHTTP_OPTION_CONNECT_TIMEOUT, &value, sizeof(value));
    ok(ret, "%lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_CONNECT_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0, "Expected 0, got %lu\n", value);

    SetLastError(0xdeadbeef);
    value = 0;
    ret = WinHttpSetOption(req, WINHTTP_OPTION_SEND_TIMEOUT, &value, sizeof(value));
    ok(ret, "%lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_SEND_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0, "Expected 0, got %lu\n", value);

    SetLastError(0xdeadbeef);
    value = 0;
    ret = WinHttpSetOption(req, WINHTTP_OPTION_RECEIVE_TIMEOUT, &value, sizeof(value));
    ok(ret, "%lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_RECEIVE_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0, "Expected 0, got %lu\n", value);

    SetLastError(0xdeadbeef);
    value = 0xbeefdead;
    ret = WinHttpSetOption(req, WINHTTP_OPTION_RESOLVE_TIMEOUT, &value, sizeof(value));
    ok(ret, "%lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_RESOLVE_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0xbeefdead, "Expected 0xbeefdead, got %lu\n", value);

    SetLastError(0xdeadbeef);
    value = 0xbeefdead;
    ret = WinHttpSetOption(req, WINHTTP_OPTION_CONNECT_TIMEOUT, &value, sizeof(value));
    ok(ret, "%lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_CONNECT_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0xbeefdead, "Expected 0xbeefdead, got %lu\n", value);

    SetLastError(0xdeadbeef);
    value = 0xbeefdead;
    ret = WinHttpSetOption(req, WINHTTP_OPTION_SEND_TIMEOUT, &value, sizeof(value));
    ok(ret, "%lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_SEND_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0xbeefdead, "Expected 0xbeefdead, got %lu\n", value);

    SetLastError(0xdeadbeef);
    value = 0xbeefdead;
    ret = WinHttpSetOption(req, WINHTTP_OPTION_RECEIVE_TIMEOUT, &value, sizeof(value));
    ok(ret, "%lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_RECEIVE_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0xbeefdead, "Expected 0xbeefdead, got %lu\n", value);

    /* Changing timeout values for session should not affect the values for a request,
     * neither should the other way around.
     */
    SetLastError(0xdeadbeef);
    value = 0xbeefdead;
    ret = WinHttpSetOption(req, WINHTTP_OPTION_RESOLVE_TIMEOUT, &value, sizeof(value));
    ok(ret, "%lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(ses, WINHTTP_OPTION_RESOLVE_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0xdead, "Expected 0xdead, got %lu\n", value);

    SetLastError(0xdeadbeef);
    value = 0xbeefdead;
    ret = WinHttpSetOption(req, WINHTTP_OPTION_CONNECT_TIMEOUT, &value, sizeof(value));
    ok(ret, "%lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(ses, WINHTTP_OPTION_CONNECT_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0xdead, "Expected 0xdead, got %lu\n", value);

    SetLastError(0xdeadbeef);
    value = 0xbeefdead;
    ret = WinHttpSetOption(req, WINHTTP_OPTION_SEND_TIMEOUT, &value, sizeof(value));
    ok(ret, "%lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(ses, WINHTTP_OPTION_SEND_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0xdead, "Expected 0xdead, got %lu\n", value);

    SetLastError(0xdeadbeef);
    value = 0xbeefdead;
    ret = WinHttpSetOption(req, WINHTTP_OPTION_RECEIVE_TIMEOUT, &value, sizeof(value));
    ok(ret, "%lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(ses, WINHTTP_OPTION_RECEIVE_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0xdead, "Expected 0xdead, got %lu\n", value);

    SetLastError(0xdeadbeef);
    value = 0xbeef;
    ret = WinHttpSetOption(ses, WINHTTP_OPTION_RESOLVE_TIMEOUT, &value, sizeof(value));
    ok(ret, "%lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_RESOLVE_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0xbeefdead, "Expected 0xbeefdead, got %lu\n", value);

    SetLastError(0xdeadbeef);
    value = 0xbeef;
    ret = WinHttpSetOption(ses, WINHTTP_OPTION_CONNECT_TIMEOUT, &value, sizeof(value));
    ok(ret, "%lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_CONNECT_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0xbeefdead, "Expected 0xbeefdead, got %lu\n", value);

    SetLastError(0xdeadbeef);
    value = 0xbeef;
    ret = WinHttpSetOption(ses, WINHTTP_OPTION_SEND_TIMEOUT, &value, sizeof(value));
    ok(ret, "%lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_SEND_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0xbeefdead, "Expected 0xbeefdead, got %lu\n", value);

    SetLastError(0xdeadbeef);
    value = 0xbeef;
    ret = WinHttpSetOption(ses, WINHTTP_OPTION_RECEIVE_TIMEOUT, &value, sizeof(value));
    ok(ret, "%lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(DWORD);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_RECEIVE_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 0xbeefdead, "Expected 0xbeefdead, got %lu\n", value);

    /* response timeout */
    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(value);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_RECEIVE_RESPONSE_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == ~0u, "got %lu\n", value);

    SetLastError(0xdeadbeef);
    value = 30000;
    ret = WinHttpSetOption(req, WINHTTP_OPTION_RECEIVE_RESPONSE_TIMEOUT, &value, sizeof(value));
    ok(ret, "%lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(value);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_RECEIVE_RESPONSE_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    todo_wine ok(value == 0xbeefdead, "got %lu\n", value);

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(value);
    ret = WinHttpQueryOption(con, WINHTTP_OPTION_RECEIVE_RESPONSE_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == ~0u, "got %lu\n", value);

    SetLastError(0xdeadbeef);
    value = 30000;
    ret = WinHttpSetOption(con, WINHTTP_OPTION_RECEIVE_RESPONSE_TIMEOUT, &value, sizeof(value));
    ok(!ret, "expected failure\n");
    ok(GetLastError() == ERROR_WINHTTP_INCORRECT_HANDLE_TYPE, "got %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(value);
    ret = WinHttpQueryOption(ses, WINHTTP_OPTION_RECEIVE_RESPONSE_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == ~0u, "got %lu\n", value);

    SetLastError(0xdeadbeef);
    value = 48878;
    ret = WinHttpSetOption(ses, WINHTTP_OPTION_RECEIVE_RESPONSE_TIMEOUT, &value, sizeof(value));
    ok(ret, "%lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(value);
    ret = WinHttpQueryOption(ses, WINHTTP_OPTION_RECEIVE_RESPONSE_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    todo_wine ok(value == 48879, "got %lu\n", value);

    SetLastError(0xdeadbeef);
    value = 48880;
    ret = WinHttpSetOption(ses, WINHTTP_OPTION_RECEIVE_RESPONSE_TIMEOUT, &value, sizeof(value));
    ok(ret, "%lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    value = 0xdeadbeef;
    size  = sizeof(value);
    ret = WinHttpQueryOption(ses, WINHTTP_OPTION_RECEIVE_RESPONSE_TIMEOUT, &value, &size);
    ok(ret, "%lu\n", GetLastError());
    ok(value == 48880, "got %lu\n", value);

    WinHttpCloseHandle(req);
    WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
}

static void test_resolve_timeout(void)
{
    HINTERNET ses, con, req;
    DWORD timeout;
    BOOL ret;

    if (! proxy_active())
    {
        ses = WinHttpOpen(L"winetest", 0, NULL, NULL, 0);
        ok(ses != NULL, "failed to open session %lu\n", GetLastError());

        timeout = 10000;
        ret = WinHttpSetOption(ses, WINHTTP_OPTION_RESOLVE_TIMEOUT, &timeout, sizeof(timeout));
        ok(ret, "failed to set resolve timeout %lu\n", GetLastError());

        con = WinHttpConnect(ses, L"nxdomain.winehq.org", 0, 0);
        ok(con != NULL, "failed to open a connection %lu\n", GetLastError());

        req = WinHttpOpenRequest(con, NULL, NULL, NULL, NULL, NULL, 0);
        ok(req != NULL, "failed to open a request %lu\n", GetLastError());

        SetLastError(0xdeadbeef);
        ret = WinHttpSendRequest(req, NULL, 0, NULL, 0, 0, 0);
        if (ret)
        {
            skip("nxdomain returned success. Broken ISP redirects?\n");
            goto done;
        }
        ok(GetLastError() == ERROR_WINHTTP_NAME_NOT_RESOLVED,
           "expected ERROR_WINHTTP_NAME_NOT_RESOLVED got %lu\n", GetLastError());

        ret = WinHttpReceiveResponse( req, NULL );
        ok( !ret && GetLastError() == ERROR_WINHTTP_INCORRECT_HANDLE_STATE, "got %lu\n", GetLastError() );

        WinHttpCloseHandle(req);
        WinHttpCloseHandle(con);
        WinHttpCloseHandle(ses);
    }
    else
       skip("Skipping host resolution tests, host resolution performed by proxy\n");

    ses = WinHttpOpen(L"winetest", 0, NULL, NULL, 0);
    ok(ses != NULL, "failed to open session %lu\n", GetLastError());

    timeout = 10000;
    ret = WinHttpSetOption(ses, WINHTTP_OPTION_RESOLVE_TIMEOUT, &timeout, sizeof(timeout));
    ok(ret, "failed to set resolve timeout %lu\n", GetLastError());

    con = WinHttpConnect(ses, L"test.winehq.org", 0, 0);
    ok(con != NULL, "failed to open a connection %lu\n", GetLastError());

    req = WinHttpOpenRequest(con, NULL, NULL, NULL, NULL, NULL, 0);
    ok(req != NULL, "failed to open a request %lu\n", GetLastError());

    ret = WinHttpSendRequest(req, NULL, 0, NULL, 0, 0, 0);
    if (!ret && GetLastError() == ERROR_WINHTTP_CANNOT_CONNECT)
    {
        skip("connection failed, skipping\n");
        goto done;
    }
    ok(ret, "failed to send request\n");

 done:
    WinHttpCloseHandle(req);
    WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
}

static const char page1[] =
"<HTML>\r\n"
"<HEAD><TITLE>winhttp test page</TITLE></HEAD>\r\n"
"<BODY>The quick brown fox jumped over the lazy dog<P></BODY>\r\n"
"</HTML>\r\n\r\n";

static const char okmsg[] =
"HTTP/1.1 200 OK\r\n"
"Server: winetest\r\n"
"\r\n";

static const char okmsg_length0[] =
"HTTP/1.1  200  OK\r\n"
"Server: winetest\r\n"
"Content-length: 0\r\n"
"\r\n";

static const char notokmsg[] =
"HTTP/1.1 400 Bad Request\r\n"
"\r\n";

static const char cookiemsg[] =
"HTTP/1.1 200 OK\r\n"
"Set-Cookie: name = value \r\n"
"Set-Cookie: NAME = value \r\n"
"\r\n";

static const char cookiemsg2[] =
"HTTP/1.1 200 OK\r\n"
"Set-Cookie: name2=value; Domain = localhost; Path=/cookie5;Expires=Wed, 13 Jan 2021 22:23:01 GMT; HttpOnly; \r\n"
"\r\n";

static const char nocontentmsg[] =
"HTTP/1.1 204 No Content\r\n"
"Server: winetest\r\n"
"\r\n";

static const char notmodified[] =
"HTTP/1.1 304 Not Modified\r\n"
"\r\n";

static const char noauthmsg[] =
"HTTP/1.1 401 Unauthorized\r\n"
"Server: winetest\r\n"
"Connection: close\r\n"
"WWW-Authenticate: Basic realm=\"placebo\"\r\n"
"Content-Length: 12\r\n"
"Content-Type: text/plain\r\n"
"\r\n";

static const char okauthmsg[] =
"HTTP/1.1 200 OK\r\n"
"Server: winetest\r\n"
"Connection: close\r\n"
"Content-Length: 11\r\n"
"Content-Type: text/plain\r\n"
"\r\n";

static const char headmsg[] =
"HTTP/1.1 200 OK\r\n"
"Content-Length: 100\r\n"
"\r\n";

static const char multiauth[] =
"HTTP/1.1 401 Unauthorized\r\n"
"Server: winetest\r\n"
"WWW-Authenticate: Bearer\r\n"
"WWW-Authenticate: Basic realm=\"placebo\"\r\n"
"WWW-Authenticate: NTLM\r\n"
"Content-Length: 10\r\n"
"Content-Type: text/plain\r\n"
"\r\n";

static const char largeauth[] =
"HTTP/1.1 401 Unauthorized\r\n"
"Server: winetest\r\n"
"WWW-Authenticate: Basic realm=\"placebo\"\r\n"
"WWW-Authenticate: NTLM\r\n"
"Content-Length: 100\r\n"
"Content-Type: text/plain\r\n"
"\r\n";

static const char passportauth[] =
"HTTP/1.1 302 Found\r\n"
"Content-Length: 0\r\n"
"Location: /\r\n"
"WWW-Authenticate: Passport1.4\r\n"
"\r\n";

static const char switchprotocols[] =
"HTTP/1.1 101 Switching Protocols\r\n"
"Server: winetest\r\n"
"Upgrade: websocket\r\n"
"Content-Length: 4\r\n"
"Connection: Upgrade\r\n";

static const char temp_redirectmsg[] =
"HTTP/1.1 307 Temporary Redirect\r\n"
"Content-Length: 0\r\n"
"Location: /temporary\r\n"
"Connection: close\r\n\r\n";

static const char perm_redirectmsg[] =
"HTTP/1.1 308 Permanent Redirect\r\n"
"Content-Length: 0\r\n"
"Location: /permanent\r\n"
"Connection: close\r\n\r\n";

static const char badreplyheadermsg[] =
"HTTP/1.1 200 OK\r\n"
"Server: winetest\r\n"
"SpaceAfterHdr  :   bad\r\n"
"OkHdr: ok\r\n"
"\r\n";

static const char nostatustext[] =
"HTTP/1.1 200\r\n"
"\r\n";

static const char proxy_pac[] =
"function FindProxyForURL(url, host) {\r\n"
"    url = url.replace(/[:/]/g, '_');\r\n"
"    return 'PROXY ' + url + '_' + host + ':8080';\r\n"
"}\r\n\r\n";

static const char unauthorized[] = "Unauthorized";
static const char hello_world[] = "Hello World";
static const char auth_unseen[] = "Auth Unseen";

struct server_info
{
    HANDLE event;
    int port;
};

#define BIG_BUFFER_LEN 0x2250

static void create_websocket_accept(const char *key, char *buf, unsigned int buflen)
{
    HCRYPTPROV provider;
    HCRYPTHASH hash;
    BYTE sha1[20];
    char data[128];
    DWORD len;

    strcpy(data, key);
    strcat(data, "258EAFA5-E914-47DA-95CA-C5AB0DC85B11");

    CryptAcquireContextW(&provider, NULL, NULL, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT);
    CryptCreateHash(provider, CALG_SHA1, 0, 0, &hash);
    CryptHashData(hash, (BYTE *)data, strlen(data), 0);

    len = sizeof(sha1);
    CryptGetHashParam(hash, HP_HASHVAL, sha1, &len, 0);
    CryptDestroyHash(hash);
    CryptReleaseContext(provider, 0);

    buf[0] = 0;
    len = buflen;
    CryptBinaryToStringA((BYTE *)sha1, sizeof(sha1), CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, buf, &len);
}

static int server_receive_request(int c, char *buffer, size_t buffer_size)
{
    int i, r;

    memset(buffer, 0, buffer_size);
    for(i = 0; i < buffer_size - 1; i++)
    {
        r = recv(c, &buffer[i], 1, 0);
        if (r != 1)
            break;
        if (i < 4) continue;
        if (buffer[i - 2] == '\n' && buffer[i] == '\n' &&
            buffer[i - 3] == '\r' && buffer[i - 1] == '\r')
            break;
    }
    return r;
}

static DWORD CALLBACK server_thread(LPVOID param)
{
    struct server_info *si = param;
    int r, c = -1, i, on;
    SOCKET s;
    struct sockaddr_in sa;
    char buffer[0x100];
    WSADATA wsaData;
    int last_request = 0;

    WSAStartup(MAKEWORD(1,1), &wsaData);

    s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == INVALID_SOCKET)
        return 1;

    on = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (char*)&on, sizeof on);

    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_port = htons(si->port);
    sa.sin_addr.S_un.S_addr = inet_addr("127.0.0.1");

    r = bind(s, (struct sockaddr *)&sa, sizeof(sa));
    if (r < 0)
        return 1;

    listen(s, 0);
    SetEvent(si->event);
    do
    {
        if (c == -1) c = accept(s, NULL, NULL);
        server_receive_request(c, buffer, sizeof(buffer));
        if (strstr(buffer, "GET /basic"))
        {
            send(c, okmsg, sizeof okmsg - 1, 0);
            send(c, page1, sizeof page1 - 1, 0);
        }
        if (strstr(buffer, "/auth_with_creds"))
        {
            send(c, okauthmsg, sizeof okauthmsg - 1, 0);
            if (strstr(buffer, "Authorization: Basic dXNlcjpwd2Q="))
                send(c, hello_world, sizeof hello_world - 1, 0);
            else
                send(c, auth_unseen, sizeof auth_unseen - 1, 0);
            continue;
        }
        if (strstr(buffer, "/auth"))
        {
            if (strstr(buffer, "Authorization: Basic dXNlcjpwd2Q="))
            {
                send(c, okauthmsg, sizeof okauthmsg - 1, 0);
                send(c, hello_world, sizeof hello_world - 1, 0);
            }
            else
            {
                send(c, noauthmsg, sizeof noauthmsg - 1, 0);
                send(c, unauthorized, sizeof unauthorized - 1, 0);
            }
            continue;
        }
        if (strstr(buffer, "/big"))
        {
            char msg[BIG_BUFFER_LEN];
            memset(msg, 'm', sizeof(msg));
            send(c, okmsg, sizeof(okmsg) - 1, 0);
            send(c, msg, sizeof(msg), 0);
        }
        if (strstr(buffer, "/no_headers"))
        {
            send(c, page1, sizeof page1 - 1, 0);
        }
        if (strstr(buffer, "GET /no_content"))
        {
            send(c, nocontentmsg, sizeof nocontentmsg - 1, 0);
            continue;
        }
        if (strstr(buffer, "GET /not_modified"))
        {
            if (strstr(buffer, "If-Modified-Since:")) send(c, notmodified, sizeof notmodified - 1, 0);
            else send(c, notokmsg, sizeof(notokmsg) - 1, 0);
            continue;
        }
        if (strstr(buffer, "HEAD /head"))
        {
            send(c, headmsg, sizeof headmsg - 1, 0);
            continue;
        }
        if (strstr(buffer, "GET /multiauth"))
        {
            send(c, multiauth, sizeof multiauth - 1, 0);
        }
        if (strstr(buffer, "GET /largeauth"))
        {
            if (strstr(buffer, "Authorization: NTLM"))
                send(c, okmsg, sizeof(okmsg) - 1, 0);
            else
            {
                send(c, largeauth, sizeof largeauth - 1, 0);
                for (i = 0; i < 100; i++) send(c, "A", 1, 0);
                continue;
            }
        }
        if (strstr(buffer, "GET /cookie5"))
        {
            if (strstr(buffer, "Cookie: name2=value\r\n"))
                send(c, okmsg, sizeof(okmsg) - 1, 0);
            else
                send(c, notokmsg, sizeof(notokmsg) - 1, 0);
        }
        if (strstr(buffer, "GET /cookie4"))
        {
            send(c, cookiemsg2, sizeof(cookiemsg2) - 1, 0);
        }
        if (strstr(buffer, "GET /cookie3"))
        {
            if (strstr(buffer, "Cookie: name=value2; NAME=value; name=value\r\n") ||
                broken(strstr(buffer, "Cookie: name=value2; name=value; NAME=value\r\n") != NULL))
                send(c, okmsg, sizeof(okmsg) - 1, 0);
            else
                send(c, notokmsg, sizeof(notokmsg) - 1, 0);
        }
        if (strstr(buffer, "GET /cookie2"))
        {
            if (strstr(buffer, "Cookie: NAME=value; name=value\r\n") ||
                broken(strstr(buffer, "Cookie: name=value; NAME=value\r\n") != NULL))
                send(c, okmsg, sizeof(okmsg) - 1, 0);
            else
                send(c, notokmsg, sizeof(notokmsg) - 1, 0);
        }
        else if (strstr(buffer, "GET /cookie"))
        {
            if (!strstr(buffer, "Cookie: name=value\r\n")) send(c, cookiemsg, sizeof(cookiemsg) - 1, 0);
            else send(c, notokmsg, sizeof(notokmsg) - 1, 0);
        }
        else if (strstr(buffer, "GET /escape"))
        {
            static const char res[] = "%0D%0A%1F%7F%3C%20%one?%1F%7F%20!%22%23$%&'()*+,-./:;%3C=%3E?@%5B%5C%5D"
                                      "%5E_%60%7B%7C%7D~%0D%0A ";
            static const char res2[] = "%0D%0A%1F%7F%3C%20%25two?%1F%7F%20!%22%23$%25&'()*+,-./:;%3C=%3E?@%5B%5C%5D"
                                       "%5E_%60%7B%7C%7D~%0D%0A ";
            static const char res3[] = "\x1f\x7f<%20%three?\x1f\x7f%20!\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~ ";
            static const char res4[] = "%0D%0A%1F%7F%3C%20%four?\x1f\x7f%20!\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~ ";
            static const char res5[] = "&text=one%C2%80%7F~";
            static const char res6[] = "&text=two%C2%80\x7f~";
            static const char res7[] = "&text=%E5%90%9B%E3%81%AE%E5%90%8D%E3%81%AF";

            if (strstr(buffer + 11, res) || strstr(buffer + 11, res2) || strstr(buffer + 11, res3) ||
                strstr(buffer + 11, res4) || strstr(buffer + 11, res5) || strstr(buffer + 11, res6) ||
                strstr(buffer + 11, res7))
            {
                send(c, okmsg, sizeof(okmsg) - 1, 0);
            }
            else send(c, notokmsg, sizeof(notokmsg) - 1, 0);
        }
        else if (strstr(buffer, "GET /passport"))
        {
            send(c, passportauth, sizeof(passportauth) - 1, 0);
        }
        else if (strstr(buffer, "GET /websocket"))
        {
            char headers[256], key[32], accept[64];
            const char *pos = strstr(buffer, "Sec-WebSocket-Key: ");
            if (pos && strstr(buffer, "Connection: Upgrade\r\n") &&
                (strstr(buffer, "Upgrade: websocket\r\n") || strstr(buffer, "Upgrade: Websocket\r\n")) &&
                strstr(buffer, "Host: ") && strstr(buffer, "Sec-WebSocket-Version: 13\r\n"))
            {
                memcpy(headers, switchprotocols, sizeof(switchprotocols));
                memcpy(key, pos + 19, 24);
                key[24] = 0;

                create_websocket_accept(key, accept, sizeof(accept));

                strcat(headers, "Sec-WebSocket-Accept: ");
                strcat(headers, accept);
                strcat(headers, "\r\n\r\n");

                send(c, headers, strlen(headers), 0);
                send(c, "data", 4, 0);
                continue;
            }
            else send(c, notokmsg, sizeof(notokmsg) - 1, 0);
        }
        else if (strstr(buffer, "POST /redirect-temp"))
        {
            send(c, temp_redirectmsg, sizeof temp_redirectmsg - 1, 0);
        }
        else if (strstr(buffer, "POST /redirect-perm"))
        {
            send(c, perm_redirectmsg, sizeof perm_redirectmsg - 1, 0);
        }
        else if (strstr(buffer, "POST /temporary") || strstr(buffer, "POST /permanent"))
        {
            char buf[32];
            recv(c, buf, sizeof(buf), 0);
            send(c, okmsg, sizeof okmsg - 1, 0);
            send(c, page1, sizeof page1 - 1, 0);
        }
        if (strstr(buffer, "GET /quit"))
        {
            send(c, okmsg, sizeof okmsg - 1, 0);
            send(c, page1, sizeof page1 - 1, 0);
            last_request = 1;
        }
        if (strstr(buffer, "POST /bad_headers"))
        {
            ok(!!strstr(buffer, "Content-Type: text/html\r\n"), "Header missing from request %s.\n", debugstr_a(buffer));
            ok(!!strstr(buffer, "Test1: Value1\r\n"), "Header missing from request %s.\n", debugstr_a(buffer));
            ok(!!strstr(buffer, "Test2: Value2\r\n"), "Header missing from request %s.\n", debugstr_a(buffer));
            ok(!!strstr(buffer, "Test3: Value3\r\n"), "Header missing from request %s.\n", debugstr_a(buffer));
            ok(!!strstr(buffer, "Test4: Value4\r\n"), "Header missing from request %s.\n", debugstr_a(buffer));
            ok(!!strstr(buffer, "Test5: Value5\r\n"), "Header missing from request %s.\n", debugstr_a(buffer));
            ok(!!strstr(buffer, "Test6: Value6\r\n"), "Header missing from request %s.\n", debugstr_a(buffer));
            ok(!!strstr(buffer, "Cookie: 111\r\n"), "Header missing from request %s.\n", debugstr_a(buffer));
            send(c, badreplyheadermsg, sizeof(badreplyheadermsg) - 1, 0);
        }
        if (strstr(buffer, "GET /proxy.pac"))
        {
            send(c, okmsg, sizeof(okmsg) - 1, 0);
            send(c, proxy_pac, sizeof(proxy_pac) - 1, 0);
        }

        if (strstr(buffer, "PUT /test") || strstr(buffer, "POST /test"))
        {
            if (strstr(buffer, "Transfer-Encoding: chunked\r\n"))
            {
                ok(!strstr(buffer, "Content-Length:"), "Unexpected Content-Length in request %s.\n", debugstr_a(buffer));
                r = recv(c, buffer, sizeof(buffer), 0);
                ok(r == 4, "got %d.\n", r);
                buffer[r] = 0;
                ok(!strcmp(buffer, "post"), "got %s.\n", debugstr_a(buffer));
            }
            else
            {
                ok(!!strstr(buffer, "Content-Length: 0\r\n"), "Header missing from request %s.\n", debugstr_a(buffer));
            }
            send(c, okmsg, sizeof(okmsg) - 1, 0);
        }

        if (strstr(buffer, "GET /cached"))
        {
            send(c, okmsg_length0, sizeof okmsg_length0 - 1, 0);
            r = server_receive_request(c, buffer, sizeof(buffer));
            ok(r > 0, "got %d.\n", r);
            ok(!!strstr(buffer, "GET /cached"), "request not found.\n");
            send(c, okmsg_length0, sizeof okmsg_length0 - 1, 0);
            r = server_receive_request(c, buffer, sizeof(buffer));
            ok(!r, "got %d, buffer[0] %d.\n", r, buffer[0]);
        }
        if (strstr(buffer, "GET /notcached"))
        {
            send(c, okmsg, sizeof okmsg - 1, 0);
            r = server_receive_request(c, buffer, sizeof(buffer));
            ok(!r, "got %d, buffer[0] %d.\n", r, buffer[0] );
        }
        if (strstr(buffer, "GET /nostatustext"))
        {
            send(c, nostatustext, sizeof nostatustext - 1, 0);
            r = server_receive_request(c, buffer, sizeof(buffer));
            ok(!r, "got %d, buffer[0] %d.\n", r, buffer[0] );
        }
        if (strstr(buffer, "GET /chunked-cut-between-delay"))
        {
            static const char reply[] =
                "HTTP/1.1 200 OK\r\n"
                "Transfer-Encoding: chunked\r\n"
                "Connection: close\r\n\r\n"
                "5\r\nhello\r\n";
            send(c, reply, sizeof(reply) - 1, 0);
            Sleep(200);
        }
        else if (strstr(buffer, "GET /chunked-cut-between"))
        {
            static const char reply[] =
                "HTTP/1.1 200 OK\r\n"
                "Transfer-Encoding: chunked\r\n"
                "Connection: close\r\n\r\n"
                "5\r\nhello\r\n";
            send(c, reply, sizeof(reply) - 1, 0);
        }
        if (strstr(buffer, "GET /chunked-cut-inside"))
        {
            static const char reply[] =
                "HTTP/1.1 200 OK\r\n"
                "Transfer-Encoding: chunked\r\n"
                "Connection: close\r\n\r\n"
                "a\r\nhel";
            send(c, reply, sizeof(reply) - 1, 0);
        }
        if (strstr(buffer, "GET /chunked-end-close-delay"))
        {
            static const char reply[] =
                "HTTP/1.1 200 OK\r\n"
                "Transfer-Encoding: chunked\r\n"
                "Connection: close\r\n\r\n"
                "5\r\nhello\r\n0\r\n";
            send(c, reply, sizeof(reply) - 1, 0);
            Sleep(200);
        }
        else if (strstr(buffer, "GET /chunked-end-close"))
        {
            static const char reply[] =
                "HTTP/1.1 200 OK\r\n"
                "Transfer-Encoding: chunked\r\n"
                "Connection: close\r\n\r\n"
                "5\r\nhello\r\n0\r\n";
            send(c, reply, sizeof(reply) - 1, 0);
        }
        if (strstr(buffer, "GET /chunked-gzip-cut"))
        {
            /* First 16 bytes of a 30-byte gzip stream for "hello gzip", cut in one chunk. */
            static const char hdr[] =
                "HTTP/1.1 200 OK\r\n"
                "Transfer-Encoding: chunked\r\n"
                "Content-Encoding: gzip\r\n"
                "Connection: close\r\n\r\n"
                "1e\r\n";
            static const unsigned char gzip_part[16] =
            {
                0x1f, 0x8b, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00,
                0x02, 0xff, 0xcb, 0x48, 0xcd, 0xc9, 0xc9, 0x57
            };
            send(c, hdr, sizeof(hdr) - 1, 0);
            send(c, (const char *)gzip_part, sizeof(gzip_part), 0);
        }
        if (strstr(buffer, "GET /gzip-large") || strstr(buffer, "GET /gzip-chunked-keepalive"))
        {
            BOOL is_chunked = !!strstr(buffer, "GET /gzip-chunked-keepalive");
            unsigned int data_len = 32768, gz_len = 10 + 5 + data_len + 8, i, pos;
            unsigned int crc = 0xffffffff;
            unsigned char *gz = malloc(gz_len);
            char hdr[256];
            int sent, iter;

            if (gz)
            {
                gz[0] = 0x1f; gz[1] = 0x8b; gz[2] = 0x08; gz[3] = 0x00;
                gz[4] = gz[5] = gz[6] = gz[7] = 0x00; gz[8] = 0x00; gz[9] = 0xff;
                gz[10] = 0x01; /* BFINAL=1, BTYPE=00 (stored) */
                gz[11] = data_len & 0xff; gz[12] = (data_len >> 8) & 0xff;
                gz[13] = (~data_len) & 0xff; gz[14] = ((~data_len) >> 8) & 0xff;
                for (i = 0; i < data_len; i++)
                {
                    unsigned char b = (unsigned char)((i * 31 + (i >> 8) * 17) & 0xff);
                    unsigned int k;
                    gz[15 + i] = b;
                    crc ^= b;
                    for (k = 0; k < 8; k++)
                        crc = (crc & 1) ? ((crc >> 1) ^ 0xedb88320u) : (crc >> 1);
                }
                crc = ~crc;
                pos = 15 + data_len;
                gz[pos++] = crc & 0xff; gz[pos++] = (crc >> 8) & 0xff;
                gz[pos++] = (crc >> 16) & 0xff; gz[pos++] = (crc >> 24) & 0xff;
                gz[pos++] = data_len & 0xff; gz[pos++] = (data_len >> 8) & 0xff;
                gz[pos++] = (data_len >> 16) & 0xff; gz[pos++] = (data_len >> 24) & 0xff;

                for (iter = 0; iter < (is_chunked ? 2 : 1); iter++)
                {
                    if (iter == 1)
                    {
                        r = server_receive_request(c, buffer, sizeof(buffer));
                        ok(r > 0 && !!strstr(buffer, "GET /gzip-chunked-keepalive"),
                           "expected second request on kept connection, got r=%d\n", r);
                        if (r <= 0) break;
                    }
                    if (is_chunked)
                        sprintf(hdr, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n"
                                     "Content-Encoding: gzip\r\nConnection: Keep-Alive\r\n\r\n%x\r\n", gz_len);
                    else
                        sprintf(hdr, "HTTP/1.1 200 OK\r\nContent-Length: %u\r\n"
                                     "Content-Encoding: gzip\r\nConnection: close\r\n\r\n", gz_len);
                    send(c, hdr, strlen(hdr), 0);
                    pos = 0;
                    while (pos < gz_len)
                    {
                        sent = send(c, (const char *)gz + pos, gz_len - pos, 0);
                        if (sent <= 0) break;
                        pos += sent;
                    }
                    if (is_chunked)
                        send(c, "\r\n0\r\n\r\n", 7, 0);
                }
                free(gz);
            }
        }
        shutdown(c, 2);
        closesocket(c);
        c = -1;

    } while (!last_request);

    closesocket(s);
    return 0;
}

static void test_basic_request(int port, const WCHAR *verb, const WCHAR *path)
{
    HINTERNET ses, con, req;
    char buffer[0x100];
    WCHAR buffer2[0x100];
    DWORD count, status, size, error, supported, first, target;
    BOOL ret;

    ses = WinHttpOpen(L"winetest", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0);
    ok(ses != NULL, "failed to open session %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = WinHttpSetOption(ses, 0, buffer, sizeof(buffer));
    ok(!ret && GetLastError() == ERROR_WINHTTP_INVALID_OPTION, "got %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = WinHttpQueryOption(ses, 0, buffer, &size);
    ok(!ret && GetLastError() == ERROR_INVALID_PARAMETER, "got %lu\n", GetLastError());

    con = WinHttpConnect(ses, L"localhost", port, 0);
    ok(con != NULL, "failed to open a connection %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = WinHttpSetOption(con, 0, buffer, sizeof(buffer));
    todo_wine ok(!ret && GetLastError() == ERROR_WINHTTP_INVALID_OPTION, "got %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = WinHttpQueryOption(con, 0, buffer, &size);
    ok(!ret && GetLastError() == ERROR_INVALID_PARAMETER, "got %lu\n", GetLastError());

    req = WinHttpOpenRequest(con, verb, path, NULL, NULL, NULL, 0);
    ok(req != NULL, "failed to open a request %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = WinHttpSetOption(req, 0, buffer, sizeof(buffer));
    ok(!ret && GetLastError() == ERROR_WINHTTP_INVALID_OPTION, "got %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = WinHttpQueryOption(req, 0, buffer, &size);
    ok(!ret && GetLastError() == ERROR_INVALID_PARAMETER, "got %lu\n", GetLastError());

    ret = WinHttpSendRequest(req, NULL, 0, NULL, 0, 0, 0);
    ok(ret, "failed to send request %lu\n", GetLastError());

    ret = WinHttpReceiveResponse(req, NULL);
    ok(ret, "failed to receive response %lu\n", GetLastError());

    status = 0xdeadbeef;
    size = sizeof(status);
    ret = WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER, NULL, &status, &size, NULL);
    ok(ret, "failed to query status code %lu\n", GetLastError());
    ok(status == HTTP_STATUS_OK, "request failed unexpectedly %lu\n", status);

    supported = first = target = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryAuthSchemes(req, &supported, &first, &target);
    error = GetLastError();
    ok(!ret, "unexpected success\n");
    ok(error == ERROR_INVALID_OPERATION, "expected ERROR_INVALID_OPERATION, got %lu\n", error);
    ok(supported == 0xdeadbeef, "got %lu\n", supported);
    ok(first == 0xdeadbeef, "got %lu\n", first);
    ok(target == 0xdeadbeef, "got %lu\n", target);

    size = sizeof(buffer2);
    memset(buffer2, 0, sizeof(buffer2));
    ret = WinHttpQueryHeaders(req, WINHTTP_QUERY_RAW_HEADERS_CRLF, NULL, buffer2, &size, NULL);
    ok(ret, "failed to query for raw headers: %lu\n", GetLastError());
    ok(!memcmp(buffer2 + lstrlenW(buffer2) - 4, L"\r\n\r\n", sizeof(L"\r\n\r\n")),
       "WinHttpQueryHeaders returned invalid end of header string\n");

    size = sizeof(buffer2);
    memset(buffer2, 0, sizeof(buffer2));
    ret = WinHttpQueryHeaders(req, WINHTTP_QUERY_RAW_HEADERS, NULL, buffer2, &size, NULL);
    ok(ret, "failed to query for raw headers: %lu\n", GetLastError());
    ok(!memcmp(buffer2 + (size / sizeof(WCHAR)) - 1, L"", sizeof(L"")),
       "WinHttpQueryHeaders returned invalid end of header string\n");
    ok(buffer2[(size / sizeof(WCHAR)) - 2] != 0, "returned string has too many NULL characters\n");

    count = 0;
    memset(buffer, 0, sizeof(buffer));
    ret = WinHttpReadData(req, buffer, sizeof buffer, &count);
    ok(ret, "failed to read data %lu\n", GetLastError());
    if (verb && !wcscmp(verb, L"PUT"))
    {
        ok(!count, "got count %ld\n", count);
    }
    else
    {
        ok(count == sizeof page1 - 1, "got count %ld\n", count);
        ok(!memcmp(buffer, page1, sizeof page1), "http data wrong\n");
    }

    WinHttpCloseHandle(req);
    WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
}

static void test_chunked_request(int port)
{
    static const WCHAR *methods[] = {L"POST", L"PUT"};
    HINTERNET ses, con, req;
    char buffer[0x100];
    unsigned int i;
    DWORD count;
    BOOL ret;

    ses = WinHttpOpen(L"winetest", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0);
    ok(ses != NULL, "failed to open session %lu\n", GetLastError());

    con = WinHttpConnect(ses, L"localhost", port, 0);
    ok(con != NULL, "failed to open a connection %lu\n", GetLastError());
    for (i = 0; i < ARRAY_SIZE(methods); ++i)
    {
        req = WinHttpOpenRequest(con, methods[i], L"/test", NULL, NULL, NULL, 0);
        ok(req != NULL, "failed to open a request %lu\n", GetLastError());

        ret = WinHttpAddRequestHeaders(req, L"Transfer-Encoding: chunked", -1, WINHTTP_ADDREQ_FLAG_ADD);
        ok(ret, "failed to add header %lu\n", GetLastError());

        strcpy(buffer, "post");
        ret = WinHttpSendRequest(req, NULL, 0, buffer, 4, 4, 0);
        ok(ret, "failed to send request %lu\n", GetLastError());
        ret = WinHttpReceiveResponse(req, NULL);
        ok(ret, "failed to receive response %lu\n", GetLastError());
        count = 0;
        memset(buffer, 0, sizeof(buffer));
        ret = WinHttpReadData(req, buffer, sizeof buffer, &count);
        ok(ret, "failed to read data %lu\n", GetLastError());
        ok(!count, "got count %ld\n", count);
        WinHttpCloseHandle(req);
    }
    WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
}

static void test_chunked_eof(int port)
{
    HINTERNET ses, con, req;
    char buffer[64];
    DWORD count, total;
    BOOL ret;

    ses = WinHttpOpen(L"winetest", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0);
    ok(ses != NULL, "failed to open session %lu\n", GetLastError());
    con = WinHttpConnect(ses, L"localhost", port, 0);
    ok(con != NULL, "failed to open a connection %lu\n", GetLastError());

    /* Cut between chunks: headers + one complete chunk + EOF */
    req = WinHttpOpenRequest(con, NULL, L"/chunked-cut-between", NULL, NULL, NULL, 0);
    ok(req != NULL, "failed to open request %lu\n", GetLastError());
    ret = WinHttpSendRequest(req, NULL, 0, NULL, 0, 0, 0);
    ok(ret, "failed to send request %lu\n", GetLastError());
    ret = WinHttpReceiveResponse(req, NULL);
    ok(ret, "failed to receive response %lu\n", GetLastError());
    total = 0;
    do
    {
        count = 0;
        SetLastError(0xdeadbeef);
        ret = WinHttpReadData(req, buffer + total, sizeof(buffer) - total, &count);
        if (ret) total += count;
    } while (ret && count);
    ok(!ret, "expected failure on chunked EOF between chunks\n");
    /* Measured on Windows 11 (26300): ERROR_WINHTTP_INVALID_SERVER_RESPONSE (12152). */
    ok(GetLastError() == ERROR_WINHTTP_INVALID_SERVER_RESPONSE, "got error %lu\n", GetLastError());
    ok(total == 5 || broken(total == 0) /* Windows 11 (26300) */, "got total %lu\n", total);
    WinHttpCloseHandle(req);

    req = WinHttpOpenRequest(con, NULL, L"/chunked-cut-between-delay", NULL, NULL, NULL, 0);
    ok(req != NULL, "failed to open request %lu\n", GetLastError());
    ret = WinHttpSendRequest(req, NULL, 0, NULL, 0, 0, 0);
    ok(ret, "failed to send request %lu\n", GetLastError());
    ret = WinHttpReceiveResponse(req, NULL);
    ok(ret, "failed to receive response %lu\n", GetLastError());
    total = 0;
    do
    {
        count = 0;
        SetLastError(0xdeadbeef);
        ret = WinHttpReadData(req, buffer + total, sizeof(buffer) - total, &count);
        if (ret) total += count;
    } while (ret && count);
    WinHttpCloseHandle(req);

    /* Cut inside a chunk: headers + chunk size 10 + 3 bytes + EOF */
    req = WinHttpOpenRequest(con, NULL, L"/chunked-cut-inside", NULL, NULL, NULL, 0);
    ok(req != NULL, "failed to open request %lu\n", GetLastError());
    ret = WinHttpSendRequest(req, NULL, 0, NULL, 0, 0, 0);
    ok(ret, "failed to send request %lu\n", GetLastError());
    ret = WinHttpReceiveResponse(req, NULL);
    ok(ret, "failed to receive response %lu\n", GetLastError());
    total = 0;
    do
    {
        count = 0;
        SetLastError(0xdeadbeef);
        ret = WinHttpReadData(req, buffer + total, sizeof(buffer) - total, &count);
        if (ret) total += count;
    } while (ret && count);
    ok(!ret, "expected failure on chunked EOF inside chunk\n");
    ok(GetLastError() == ERROR_WINHTTP_INVALID_SERVER_RESPONSE, "got error %lu\n", GetLastError());
    ok(total == 3, "got total %lu\n", total);
    count = 99;
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryDataAvailable(req, &count);
    /* Windows 11 (26300) returns ERROR_WINHTTP_OPERATION_CANCELLED (12017) after this error. */
    ok(!ret && (GetLastError() == ERROR_WINHTTP_INVALID_SERVER_RESPONSE ||
                broken(GetLastError() == ERROR_WINHTTP_OPERATION_CANCELLED)),
       "QueryDataAvailable after error: ret %d, err %lu\n", ret, GetLastError());
    WinHttpCloseHandle(req);

    /* Chunked gzip answer cut in the middle of one chunk */
    {
        DWORD decomp = WINHTTP_DECOMPRESSION_FLAG_ALL;
        req = WinHttpOpenRequest(con, NULL, L"/chunked-gzip-cut", NULL, NULL, NULL, 0);
        ok(req != NULL, "failed to open request %lu\n", GetLastError());
        ret = WinHttpSetOption(req, WINHTTP_OPTION_DECOMPRESSION, &decomp, sizeof(decomp));
        ok(ret, "failed to set decompression %lu\n", GetLastError());
        ret = WinHttpSendRequest(req, NULL, 0, NULL, 0, 0, 0);
        ok(ret, "failed to send request %lu\n", GetLastError());
        SetLastError(0xdeadbeef);
        ret = WinHttpReceiveResponse(req, NULL);
        /* Measured on Windows 11 (26300): ReceiveResponse fails with 12152, then
         * ReadData and QueryDataAvailable fail with ERROR_WINHTTP_INCORRECT_HANDLE_STATE (12019). */
        ok(!ret && GetLastError() == ERROR_WINHTTP_INVALID_SERVER_RESPONSE,
           "ReceiveResponse on cut chunked gzip: ret %d, err %lu\n", ret, GetLastError());
        count = 99;
        SetLastError(0xdeadbeef);
        ret = WinHttpReadData(req, buffer, sizeof(buffer), &count);
        ok(!ret && GetLastError() == ERROR_WINHTTP_INCORRECT_HANDLE_STATE,
           "ReadData after failed gzip ReceiveResponse: ret %d, err %lu\n", ret, GetLastError());
        count = 99;
        SetLastError(0xdeadbeef);
        ret = WinHttpQueryDataAvailable(req, &count);
        ok(!ret && GetLastError() == ERROR_WINHTTP_INCORRECT_HANDLE_STATE,
           "QueryDataAvailable after gzip error: ret %d, err %lu\n", ret, GetLastError());
        WinHttpCloseHandle(req);
    }

    /* Missing final CRLF after 0\r\n fails with 12152 on Windows 11 (26300). */
    req = WinHttpOpenRequest(con, NULL, L"/chunked-end-close", NULL, NULL, NULL, 0);
    ok(req != NULL, "failed to open request %lu\n", GetLastError());
    ret = WinHttpSendRequest(req, NULL, 0, NULL, 0, 0, 0);
    ok(ret, "failed to send request %lu\n", GetLastError());
    ret = WinHttpReceiveResponse(req, NULL);
    ok(ret, "failed to receive response %lu\n", GetLastError());
    total = 0;
    do
    {
        count = 0;
        SetLastError(0xdeadbeef);
        ret = WinHttpReadData(req, buffer + total, sizeof(buffer) - total, &count);
        if (ret) total += count;
    } while (ret && count);
    ok(!ret && GetLastError() == ERROR_WINHTTP_INVALID_SERVER_RESPONSE,
       "chunked-end-close: ret %d, err %lu\n", ret, GetLastError());
    ok(total == 5 || broken(total == 0) /* Windows 11 (26300) */, "got total %lu\n", total);
    WinHttpCloseHandle(req);

    req = WinHttpOpenRequest(con, NULL, L"/chunked-end-close-delay", NULL, NULL, NULL, 0);
    ok(req != NULL, "failed to open request %lu\n", GetLastError());
    ret = WinHttpSendRequest(req, NULL, 0, NULL, 0, 0, 0);
    ok(ret, "failed to send request %lu\n", GetLastError());
    ret = WinHttpReceiveResponse(req, NULL);
    ok(ret, "failed to receive response %lu\n", GetLastError());
    total = 0;
    do
    {
        count = 0;
        SetLastError(0xdeadbeef);
        ret = WinHttpReadData(req, buffer + total, sizeof(buffer) - total, &count);
        if (ret) total += count;
    } while (ret && count);
    WinHttpCloseHandle(req);

    WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
}

static void test_gzip_large_and_keepalive(int port)
{
    static const DWORD chunk_sizes[] = { 10000, 3000 };
    const unsigned int data_len = 32768;
    unsigned char *expected, *got;
    DWORD decomp = WINHTTP_DECOMPRESSION_FLAG_ALL;
    HINTERNET ses, con, req;
    unsigned int i, total;
    DWORD count;
    BOOL ret;

    expected = malloc(data_len);
    got = malloc(data_len + 10000);
    if (!expected || !got) { free(expected); free(got); return; }
    for (i = 0; i < data_len; i++)
        expected[i] = (unsigned char)((i * 31 + (i >> 8) * 17) & 0xff);

    ses = WinHttpOpen(L"winetest", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0);
    ok(ses != NULL, "failed to open session %lu\n", GetLastError());
    con = WinHttpConnect(ses, L"localhost", port, 0);
    ok(con != NULL, "failed to open connection %lu\n", GetLastError());

    /* C2: gzip_fill_buffer must not overwrite unread bytes when read size > remainder */
    for (i = 0; i < ARRAY_SIZE(chunk_sizes); i++)
    {
        req = WinHttpOpenRequest(con, NULL, L"/gzip-large", NULL, NULL, NULL, 0);
        ok(req != NULL, "failed to open request %lu\n", GetLastError());
        ret = WinHttpSetOption(req, WINHTTP_OPTION_DECOMPRESSION, &decomp, sizeof(decomp));
        ok(ret, "failed to set decompression %lu\n", GetLastError());
        ret = WinHttpSendRequest(req, NULL, 0, NULL, 0, 0, 0);
        ok(ret, "failed to send request %lu\n", GetLastError());
        ret = WinHttpReceiveResponse(req, NULL);
        ok(ret, "failed to receive response %lu\n", GetLastError());
        total = 0;
        do
        {
            count = 0;
            ret = WinHttpReadData(req, got + total, chunk_sizes[i], &count);
            ok(ret, "chunk %lu: WinHttpReadData failed %lu\n", chunk_sizes[i], GetLastError());
            total += count;
        } while (ret && count && total < data_len);
        ok(total == data_len, "chunk %lu: got %u bytes, expected %u\n", chunk_sizes[i], total, data_len);
        if (total == data_len)
            ok(!memcmp(got, expected, data_len), "chunk %lu: gzip data corrupted\n", chunk_sizes[i]);
        WinHttpCloseHandle(req);
    }

    /* S1: two chunked gzip answers (>16 KB chunk) on one kept connection */
    for (i = 0; i < 2; i++)
    {
        req = WinHttpOpenRequest(con, NULL, L"/gzip-chunked-keepalive", NULL, NULL, NULL, 0);
        ok(req != NULL, "keepalive %u: failed to open request %lu\n", i, GetLastError());
        ret = WinHttpSetOption(req, WINHTTP_OPTION_DECOMPRESSION, &decomp, sizeof(decomp));
        ok(ret, "keepalive %u: failed to set decompression %lu\n", i, GetLastError());
        ret = WinHttpSendRequest(req, NULL, 0, NULL, 0, 0, 0);
        ok(ret, "keepalive %u: failed to send request %lu\n", i, GetLastError());
        ret = WinHttpReceiveResponse(req, NULL);
        ok(ret, "keepalive %u: failed to receive response %lu\n", i, GetLastError());
        total = 0;
        do
        {
            count = 0;
            ret = WinHttpReadData(req, got + total, 10000, &count);
            ok(ret, "keepalive %u: WinHttpReadData failed %lu\n", i, GetLastError());
            total += count;
        } while (ret && count && total < data_len);
        ok(total == data_len, "keepalive %u: got %u bytes, expected %u\n", i, total, data_len);
        if (total == data_len)
            ok(!memcmp(got, expected, data_len), "keepalive %u: gzip data corrupted\n", i);
        WinHttpCloseHandle(req);
    }

    WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
    free(expected);
    free(got);
}

static void test_basic_authentication(int port)
{
    HINTERNET ses, con, req;
    DWORD status, size, error, supported, first, target;
    char buffer[32];
    BOOL ret;

    ses = WinHttpOpen(L"winetest", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0);
    ok(ses != NULL, "failed to open session %lu\n", GetLastError());

    con = WinHttpConnect(ses, L"localhost", port, 0);
    ok(con != NULL, "failed to open a connection %lu\n", GetLastError());

    req = WinHttpOpenRequest(con, NULL, L"/auth", NULL, NULL, NULL, 0);
    ok(req != NULL, "failed to open a request %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = WinHttpQueryAuthSchemes(NULL, NULL, NULL, NULL);
    error = GetLastError();
    ok(!ret, "expected failure\n");
    ok(error == ERROR_INVALID_HANDLE, "expected ERROR_INVALID_HANDLE, got %lu\n", error);

    SetLastError(0xdeadbeef);
    ret = WinHttpQueryAuthSchemes(req, NULL, NULL, NULL);
    error = GetLastError();
    ok(!ret, "expected failure\n");
    ok(error == ERROR_INVALID_PARAMETER || error == ERROR_INVALID_OPERATION, "got %lu\n", error);

    supported = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryAuthSchemes(req, &supported, NULL, NULL);
    error = GetLastError();
    ok(!ret, "expected failure\n");
    ok(error == ERROR_INVALID_PARAMETER || error == ERROR_INVALID_OPERATION, "got %lu\n", error);
    ok(supported == 0xdeadbeef, "got %lu\n", supported);

    supported = first = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryAuthSchemes(req, &supported, &first, NULL);
    error = GetLastError();
    ok(!ret, "expected failure\n");
    ok(error == ERROR_INVALID_PARAMETER || error == ERROR_INVALID_OPERATION, "got %lu\n", error);
    ok(supported == 0xdeadbeef, "got %lu\n", supported);
    ok(first == 0xdeadbeef, "got %lu\n", first);

    supported = first = target = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryAuthSchemes(req, &supported, &first, &target);
    error = GetLastError();
    ok(!ret, "expected failure\n");
    ok(error == ERROR_INVALID_OPERATION, "expected ERROR_INVALID_OPERATION, got %lu\n", error);
    ok(supported == 0xdeadbeef, "got %lu\n", supported);
    ok(first == 0xdeadbeef, "got %lu\n", first);
    ok(target == 0xdeadbeef, "got %lu\n", target);

    supported = first = target = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryAuthSchemes(NULL, &supported, &first, &target);
    error = GetLastError();
    ok(!ret, "expected failure\n");
    ok(error == ERROR_INVALID_HANDLE, "expected ERROR_INVALID_HANDLE, got %lu\n", error);
    ok(supported == 0xdeadbeef, "got %lu\n", supported);
    ok(first == 0xdeadbeef, "got %lu\n", first);
    ok(target == 0xdeadbeef, "got %lu\n", target);

    ret = WinHttpSendRequest(req, NULL, 0, NULL, 0, 0, 0);
    ok(ret, "failed to send request %lu\n", GetLastError());

    ret = WinHttpReceiveResponse(req, NULL);
    ok(ret, "failed to receive response %lu\n", GetLastError());

    status = 0xdeadbeef;
    size = sizeof(status);
    ret = WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER, NULL, &status, &size, NULL);
    ok(ret, "failed to query status code %lu\n", GetLastError());
    ok(status == HTTP_STATUS_DENIED, "request failed unexpectedly %lu\n", status);

    size = 0;
    ret = WinHttpReadData(req, buffer, sizeof(buffer), &size);
    error = GetLastError();
    ok(ret || broken(error == ERROR_WINHTTP_SHUTDOWN || error == ERROR_WINHTTP_TIMEOUT) /* XP */, "failed to read data %lu\n", GetLastError());
    if (ret)
    {
        ok(size == 12, "expected 12, got %lu\n", size);
        ok(!memcmp(buffer, unauthorized, 12), "got %s\n", buffer);
    }

    supported = first = target = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryAuthSchemes(req, &supported, &first, &target);
    error = GetLastError();
    ok(ret, "failed to query authentication schemes %lu\n", error);
    ok(error == ERROR_SUCCESS, "got %lu\n", error);
    ok(supported == WINHTTP_AUTH_SCHEME_BASIC, "got %lu\n", supported);
    ok(first == WINHTTP_AUTH_SCHEME_BASIC, "got %lu\n", first);
    ok(target == WINHTTP_AUTH_TARGET_SERVER, "got %lu\n", target);

    SetLastError(0xdeadbeef);
    ret = WinHttpSetCredentials(req, WINHTTP_AUTH_TARGET_SERVER, WINHTTP_AUTH_SCHEME_NTLM, NULL, NULL, NULL);
    error = GetLastError();
    ok(ret, "failed to set credentials %lu\n", error);
    ok(error == ERROR_SUCCESS, "got %lu\n", error);

    ret = WinHttpSetCredentials(req, WINHTTP_AUTH_TARGET_SERVER, WINHTTP_AUTH_SCHEME_PASSPORT, NULL, NULL, NULL);
    ok(ret, "failed to set credentials %lu\n", GetLastError());

    ret = WinHttpSetCredentials(req, WINHTTP_AUTH_TARGET_SERVER, WINHTTP_AUTH_SCHEME_NEGOTIATE, NULL, NULL, NULL);
    ok(ret, "failed to set credentials %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = WinHttpSetCredentials(req, WINHTTP_AUTH_TARGET_SERVER, WINHTTP_AUTH_SCHEME_DIGEST, NULL, NULL, NULL);
    error = GetLastError();
    ok(!ret, "expected failure\n");
    ok(error == ERROR_INVALID_PARAMETER, "expected ERROR_INVALID_PARAMETER, got %lu\n", error);

    SetLastError(0xdeadbeef);
    ret = WinHttpSetCredentials(req, WINHTTP_AUTH_TARGET_SERVER, WINHTTP_AUTH_SCHEME_BASIC, NULL, NULL, NULL);
    error = GetLastError();
    ok(!ret, "expected failure\n");
    ok(error == ERROR_INVALID_PARAMETER, "expected ERROR_INVALID_PARAMETER, got %lu\n", error);

    SetLastError(0xdeadbeef);
    ret = WinHttpSetCredentials(req, WINHTTP_AUTH_TARGET_SERVER, WINHTTP_AUTH_SCHEME_BASIC, L"user", NULL, NULL);
    error = GetLastError();
    ok(!ret, "expected failure\n");
    ok(error == ERROR_INVALID_PARAMETER, "expected ERROR_INVALID_PARAMETER, got %lu\n", error);

    SetLastError(0xdeadbeef);
    ret = WinHttpSetCredentials(req, WINHTTP_AUTH_TARGET_SERVER, WINHTTP_AUTH_SCHEME_BASIC, NULL, L"pwd", NULL);
    error = GetLastError();
    ok(!ret, "expected failure\n");
    ok(error == ERROR_INVALID_PARAMETER, "expected ERROR_INVALID_PARAMETER, got %lu\n", error);

    ret = WinHttpSetCredentials(req, WINHTTP_AUTH_TARGET_SERVER, WINHTTP_AUTH_SCHEME_BASIC, L"user", L"pwd", NULL);
    ok(ret, "failed to set credentials %lu\n", GetLastError());

    ret = WinHttpSendRequest(req, NULL, 0, NULL, 0, 0, 0);
    ok(ret, "failed to send request %lu\n", GetLastError());

    ret = WinHttpReceiveResponse(req, NULL);
    ok(ret, "failed to receive response %lu\n", GetLastError());

    status = 0xdeadbeef;
    size = sizeof(status);
    ret = WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER, NULL, &status, &size, NULL);
    ok(ret, "failed to query status code %lu\n", GetLastError());
    ok(status == HTTP_STATUS_OK, "request failed unexpectedly %lu\n", status);

    size = 0;
    ret = WinHttpReadData(req, buffer, sizeof(buffer), &size);
    error = GetLastError();
    ok(ret || broken(error == ERROR_WINHTTP_SHUTDOWN || error == ERROR_WINHTTP_TIMEOUT) /* XP */, "failed to read data %lu\n", GetLastError());
    if (ret)
    {
        ok(size == 11, "expected 11, got %lu\n", size);
        ok(!memcmp(buffer, hello_world, 11), "got %s\n", buffer);
    }

    WinHttpCloseHandle(req);
    WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);

    /* now set the credentials first to show that they get sent with the first request */
    ses = WinHttpOpen(L"winetest", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0);
    ok(ses != NULL, "failed to open session %lu\n", GetLastError());

    con = WinHttpConnect(ses, L"localhost", port, 0);
    ok(con != NULL, "failed to open a connection %lu\n", GetLastError());

    req = WinHttpOpenRequest(con, NULL, L"/auth_with_creds", NULL, NULL, NULL, 0);
    ok(req != NULL, "failed to open a request %lu\n", GetLastError());

    ret = WinHttpSetCredentials(req, WINHTTP_AUTH_TARGET_SERVER, WINHTTP_AUTH_SCHEME_BASIC, L"user", L"pwd", NULL);
    ok(ret, "failed to set credentials %lu\n", GetLastError());

    ret = WinHttpSendRequest(req, NULL, 0, NULL, 0, 0, 0);
    ok(ret, "failed to send request %lu\n", GetLastError());

    ret = WinHttpReceiveResponse(req, NULL);
    ok(ret, "failed to receive response %lu\n", GetLastError());

    status = 0xdeadbeef;
    size = sizeof(status);
    ret = WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER, NULL, &status, &size, NULL);
    ok(ret, "failed to query status code %lu\n", GetLastError());
    ok(status == HTTP_STATUS_OK, "request failed unexpectedly %lu\n", status);

    size = 0;
    ret = WinHttpReadData(req, buffer, sizeof(buffer), &size);
    error = GetLastError();
    ok(ret || broken(error == ERROR_WINHTTP_SHUTDOWN || error == ERROR_WINHTTP_TIMEOUT) /* XP */, "failed to read data %lu\n", GetLastError());
    if (ret)
    {
        ok(size == 11, "expected 11, got %lu\n", size);
        ok(!memcmp(buffer, hello_world, 11), "got %s\n", buffer);
    }

    WinHttpCloseHandle(req);
    WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);

    /* credentials set with WinHttpSetCredentials take precedence over those set through options */

    ses = WinHttpOpen(L"winetest", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0);
    ok(ses != NULL, "failed to open session %lu\n", GetLastError());

    con = WinHttpConnect(ses, L"localhost", port, 0);
    ok(con != NULL, "failed to open a connection %lu\n", GetLastError());

    req = WinHttpOpenRequest(con, NULL, L"/auth", NULL, NULL, NULL, 0);
    ok(req != NULL, "failed to open a request %lu\n", GetLastError());

    ret = WinHttpSetCredentials(req, WINHTTP_AUTH_TARGET_SERVER, WINHTTP_AUTH_SCHEME_BASIC, L"user", L"pwd", NULL);
    ok(ret, "failed to set credentials %lu\n", GetLastError());

    ret = WinHttpSetOption(req, WINHTTP_OPTION_USERNAME, (void *)L"user", lstrlenW(L"user"));
    ok(ret, "failed to set username %lu\n", GetLastError());

    ret = WinHttpSetOption(req, WINHTTP_OPTION_PASSWORD, (void *)L"pwd2", lstrlenW(L"pwd2"));
    ok(ret, "failed to set password %lu\n", GetLastError());

    ret = WinHttpSendRequest(req, NULL, 0, NULL, 0, 0, 0);
    ok(ret, "failed to send request %lu\n", GetLastError());

    ret = WinHttpReceiveResponse(req, NULL);
    ok(ret, "failed to receive response %lu\n", GetLastError());

    status = 0xdeadbeef;
    size = sizeof(status);
    ret = WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER, NULL, &status, &size, NULL);
    ok(ret, "failed to query status code %lu\n", GetLastError());
    ok(status == HTTP_STATUS_OK, "request failed unexpectedly %lu\n", status);

    WinHttpCloseHandle(req);
    WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);

    ses = WinHttpOpen(L"winetest", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0);
    ok(ses != NULL, "failed to open session %lu\n", GetLastError());

    con = WinHttpConnect(ses, L"localhost", port, 0);
    ok(con != NULL, "failed to open a connection %lu\n", GetLastError());

    req = WinHttpOpenRequest(con, NULL, L"/auth", NULL, NULL, NULL, 0);
    ok(req != NULL, "failed to open a request %lu\n", GetLastError());

    ret = WinHttpSetOption(req, WINHTTP_OPTION_USERNAME, (void *)L"user", lstrlenW(L"user"));
    ok(ret, "failed to set username %lu\n", GetLastError());

    ret = WinHttpSetOption(req, WINHTTP_OPTION_PASSWORD, (void *)L"pwd", lstrlenW(L"pwd"));
    ok(ret, "failed to set password %lu\n", GetLastError());

    ret = WinHttpSetCredentials(req, WINHTTP_AUTH_TARGET_SERVER, WINHTTP_AUTH_SCHEME_BASIC, L"user", L"pwd2", NULL);
    ok(ret, "failed to set credentials %lu\n", GetLastError());

    ret = WinHttpSendRequest(req, NULL, 0, NULL, 0, 0, 0);
    ok(ret, "failed to send request %lu\n", GetLastError());

    ret = WinHttpReceiveResponse(req, NULL);
    ok(ret, "failed to receive response %lu\n", GetLastError());

    status = 0xdeadbeef;
    size = sizeof(status);
    ret = WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER, NULL, &status, &size, NULL);
    ok(ret, "failed to query status code %lu\n", GetLastError());
    ok(status == HTTP_STATUS_DENIED, "request failed unexpectedly %lu\n", status);

    WinHttpCloseHandle(req);
    WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
}

static void test_multi_authentication(int port)
{
    HINTERNET ses, con, req;
    DWORD supported, first, target, size, index;
    WCHAR buf[512];
    BOOL ret;

    ses = WinHttpOpen(L"winetest", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0);
    ok(ses != NULL, "failed to open session %lu\n", GetLastError());

    con = WinHttpConnect(ses, L"localhost", port, 0);
    ok(con != NULL, "failed to open a connection %lu\n", GetLastError());

    req = WinHttpOpenRequest(con, L"GET", L"/multiauth", NULL, NULL, NULL, 0);
    ok(req != NULL, "failed to open a request %lu\n", GetLastError());

    ret = WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                             WINHTTP_NO_REQUEST_DATA,0, 0, 0 );
    ok(ret, "expected success\n");

    ret = WinHttpReceiveResponse(req, NULL);
    ok(ret, "expected success\n");

    supported = first = target = 0xdeadbeef;
    ret = WinHttpQueryAuthSchemes(req, &supported, &first, &target);
    ok(ret, "expected success\n");
    ok(supported == (WINHTTP_AUTH_SCHEME_BASIC | WINHTTP_AUTH_SCHEME_NTLM), "got %#lx\n", supported);
    ok(target == WINHTTP_AUTH_TARGET_SERVER, "got %#lx\n", target);
    ok(first == WINHTTP_AUTH_SCHEME_BASIC, "got %#lx\n", first);

    index = 0;
    size = sizeof(buf);
    ret = WinHttpQueryHeaders(req, WINHTTP_QUERY_CUSTOM, L"WWW-Authenticate", buf, &size, &index);
    ok(ret, "expected success\n");
    ok(!lstrcmpW(buf, L"Bearer"), "buf = %s\n", wine_dbgstr_w(buf));
    ok(size == lstrlenW(buf) * sizeof(WCHAR), "size = %lu\n", size);
    ok(index == 1, "index = %lu\n", index);

    index = 0;
    size = 0xdeadbeef;
    ret = WinHttpQueryHeaders(req, WINHTTP_QUERY_CUSTOM, L"WWW-Authenticate", NULL, &size, &index);
    ok(!ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER,
       "WinHttpQueryHeaders returned %d(%lu)\n", ret, GetLastError());
    ok(size == (lstrlenW(buf) + 1) * sizeof(WCHAR), "size = %lu\n", size);
    ok(index == 0, "index = %lu\n", index);

    WinHttpCloseHandle(req);
    WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
}

static void test_large_data_authentication(int port)
{
    HINTERNET ses, con, req;
    DWORD status, size;
    BOOL ret;

    ses = WinHttpOpen(L"winetest", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0);
    ok(ses != NULL, "failed to open session %lu\n", GetLastError());

    con = WinHttpConnect(ses, L"localhost", port, 0);
    ok(con != NULL, "failed to open a connection %lu\n", GetLastError());

    req = WinHttpOpenRequest(con, L"GET", L"/largeauth", NULL, NULL, NULL, 0);
    ok(req != NULL, "failed to open a request %lu\n", GetLastError());

    ret = WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
    ok(ret, "expected success\n");

    ret = WinHttpReceiveResponse(req, NULL);
    ok(ret, "expected success\n");

    size = sizeof(status);
    ret = WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL,
                              &status, &size, NULL);
    ok(ret, "expected success\n");
    ok(status == HTTP_STATUS_DENIED, "got %lu\n", status);

    ret = WinHttpSetCredentials(req, WINHTTP_AUTH_TARGET_SERVER, WINHTTP_AUTH_SCHEME_NTLM, L"user", L"pwd", NULL);
    ok(ret, "expected success\n");

    ret = WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
    ok(ret, "expected success %lu\n", GetLastError());

    ret = WinHttpReceiveResponse(req, NULL);
    ok(ret, "expected success\n");

    size = sizeof(status);
    ret = WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL,
                              &status, &size, NULL);
    ok(ret, "expected success\n");
    ok(status == HTTP_STATUS_OK, "got %lu\n", status);

    WinHttpCloseHandle(req);
    WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
}

static void test_no_headers(int port)
{
    HINTERNET ses, con, req;
    DWORD error, size;
    WCHAR buf[10];
    BOOL ret;

    ses = WinHttpOpen(L"winetest", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0);
    ok(ses != NULL, "failed to open session %lu\n", GetLastError());

    con = WinHttpConnect(ses, L"localhost", port, 0);
    ok(con != NULL, "failed to open a connection %lu\n", GetLastError());

    req = WinHttpOpenRequest(con, NULL, L"/no_headers", NULL, NULL, NULL, 0);
    ok(req != NULL, "failed to open a request %lu\n", GetLastError());

    ret = WinHttpSendRequest(req, NULL, 0, NULL, 0, 0, 0);
    if (!ret)
    {
        error = GetLastError();
        ok(error == ERROR_WINHTTP_INVALID_SERVER_RESPONSE, "got %lu\n", error);
    }
    else
    {
        SetLastError(0xdeadbeef);
        ret = WinHttpReceiveResponse(req, NULL);
        error = GetLastError();
        ok(!ret, "expected failure\n");
        ok(error == ERROR_WINHTTP_INVALID_SERVER_RESPONSE, "got %lu\n", error);
    }

    WinHttpCloseHandle(req);

    req = WinHttpOpenRequest(con, NULL, L"/nostatustext", NULL, NULL, NULL, 0);
    ok(req != NULL, "failed to open a request %lu\n", GetLastError());

    ret = WinHttpSendRequest(req, NULL, 0, NULL, 0, 0, 0);
    ok(ret, "got %lu\n", GetLastError());

    ret = WinHttpReceiveResponse(req, NULL);
    ok(ret, "got %lu\n", GetLastError());

    memset(buf, 0xcc, sizeof(buf));
    size = sizeof(buf);
    ret = WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_TEXT, NULL, buf, &size, NULL);
    ok(ret, "got %lu\n", GetLastError());
    ok(!buf[0], "got %x\n", buf[0]);

    WinHttpCloseHandle(req);
    WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
}

static void test_no_content(int port)
{
    HINTERNET ses, con, req;
    char buf[128];
    DWORD size, len = sizeof(buf), bytes_read, status;
    BOOL ret;

    ses = WinHttpOpen(L"winetest", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0);
    ok(ses != NULL, "failed to open session %lu\n", GetLastError());

    con = WinHttpConnect(ses, L"localhost", port, 0);
    ok(con != NULL, "failed to open a connection %lu\n", GetLastError());

    req = WinHttpOpenRequest(con, NULL, L"/no_content", NULL, NULL, NULL, 0);
    ok(req != NULL, "failed to open a request %lu\n", GetLastError());

    size = 12345;
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryDataAvailable(req, &size);
    ok(!ret, "expected error\n");
    ok(GetLastError() == ERROR_WINHTTP_INCORRECT_HANDLE_STATE,
       "expected ERROR_WINHTTP_INCORRECT_HANDLE_STATE, got %lu\n", GetLastError());
    ok(size == 12345, "expected 12345, got %lu\n", size);

    ret = WinHttpSendRequest(req, NULL, 0, NULL, 0, 0, 0);
    ok(ret, "expected success\n");

    ret = WinHttpReceiveResponse(req, NULL);
    ok(ret, "expected success\n");

    status = 0xdeadbeef;
    size = sizeof(status);
    ret = WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                              NULL, &status, &size, NULL);
    ok(ret, "expected success\n");
    ok(status == HTTP_STATUS_NO_CONTENT, "expected status 204, got %lu\n", status);

    SetLastError(0xdeadbeef);
    size = sizeof(status);
    status = 12345;
    ret = WinHttpQueryHeaders(req, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER,
                              NULL, &status, &size, 0);
    ok(!ret, "expected no content-length header\n");
    ok(GetLastError() == ERROR_WINHTTP_HEADER_NOT_FOUND, "wrong error %lu\n", GetLastError());
    ok(status == 12345, "expected 0, got %lu\n", status);

    SetLastError(0xdeadbeef);
    size = 12345;
    ret = WinHttpQueryDataAvailable(req, &size);
    ok(ret, "expected success\n");
    ok(GetLastError() == ERROR_SUCCESS, "wrong error %lu\n", GetLastError());
    ok(!size, "expected 0, got %lu\n", size);

    SetLastError(0xdeadbeef);
    ret = WinHttpReadData(req, buf, len, &bytes_read);
    ok(ret, "expected success\n");
    ok(GetLastError() == ERROR_SUCCESS, "wrong error %lu\n", GetLastError());
    ok(!bytes_read, "expected 0, got %lu\n", bytes_read);

    size = 12345;
    ret = WinHttpQueryDataAvailable(req, &size);
    ok(ret, "expected success\n");
    ok(size == 0, "expected 0, got %lu\n", size);

    WinHttpCloseHandle(req);

    size = 12345;
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryDataAvailable(req, &size);
    ok(!ret, "expected error\n");
    ok(GetLastError() == ERROR_INVALID_HANDLE, "expected ERROR_INVALID_HANDLE, got %#lx\n", GetLastError());
    ok(size == 12345, "expected 12345, got %lu\n", size);

    WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
}

static void test_head_request(int port)
{
    HINTERNET ses, con, req;
    char buf[128];
    DWORD size, len, count, status;
    BOOL ret;

    ses = WinHttpOpen(L"winetest", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0);
    ok(ses != NULL, "failed to open session %lu\n", GetLastError());

    con = WinHttpConnect(ses, L"localhost", port, 0);
    ok(con != NULL, "failed to open a connection %lu\n", GetLastError());

    req = WinHttpOpenRequest(con, L"HEAD", L"/head", NULL, NULL, NULL, 0);
    ok(req != NULL, "failed to open a request %lu\n", GetLastError());

    ret = WinHttpSendRequest(req, NULL, 0, NULL, 0, 0, 0);
    ok(ret, "failed to send request %lu\n", GetLastError());

    ret = WinHttpReceiveResponse(req, NULL);
    ok(ret, "failed to receive response %lu\n", GetLastError());

    status = 0xdeadbeef;
    size = sizeof(status);
    ret = WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                              NULL, &status, &size, NULL);
    ok(ret, "failed to get status code %lu\n", GetLastError());
    ok(status == HTTP_STATUS_OK, "got %lu\n", status);

    len = 0xdeadbeef;
    size = sizeof(len);
    ret = WinHttpQueryHeaders(req, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER,
                              NULL, &len, &size, 0);
    ok(ret, "failed to get content-length header %lu\n", GetLastError());
    ok(len == HTTP_STATUS_CONTINUE, "got %lu\n", len);

    count = 0xdeadbeef;
    ret = WinHttpQueryDataAvailable(req, &count);
    ok(ret, "failed to query data available %lu\n", GetLastError());
    ok(!count, "got %lu\n", count);

    len = sizeof(buf);
    count = 0xdeadbeef;
    ret = WinHttpReadData(req, buf, len, &count);
    ok(ret, "failed to read data %lu\n", GetLastError());
    ok(!count, "got %lu\n", count);

    count = 0xdeadbeef;
    ret = WinHttpQueryDataAvailable(req, &count);
    ok(ret, "failed to query data available %lu\n", GetLastError());
    ok(!count, "got %lu\n", count);

    WinHttpCloseHandle(req);
    WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
}

static void test_redirect(int port, const WCHAR *path, const WCHAR *target)
{
    HINTERNET ses, con, req;
    char buf[128];
    DWORD size, len, count, status;
    WCHAR url[128], expected[128];
    BOOL ret;

    ses = WinHttpOpen(L"winetest", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0);
    ok(ses != NULL, "failed to open session %lu\n", GetLastError());

    con = WinHttpConnect(ses, L"localhost", port, 0);
    ok(con != NULL, "failed to open a connection %lu\n", GetLastError());

    req = WinHttpOpenRequest(con, L"POST", path, NULL, NULL, NULL, 0);
    ok(req != NULL, "failed to open a request %lu\n", GetLastError());

    url[0] = 0;
    size = sizeof(url);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_URL, url, &size);
    ok(ret, "got %lu\n", GetLastError());
    swprintf(expected, ARRAY_SIZE(expected), L"http://localhost:%u%s", port, path);
    ok(!wcscmp(url, expected), "expected %s got %s\n", wine_dbgstr_w(expected), wine_dbgstr_w(url));

    ret = WinHttpSendRequest(req, NULL, 0, (void *)"data", sizeof("data"), sizeof("data"), 0);
    ok(ret, "failed to send request %lu\n", GetLastError());

    url[0] = 0;
    size = sizeof(url);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_URL, url, &size);
    ok(ret, "got %lu\n", GetLastError());
    ok(!wcscmp(url, expected), "expected %s got %s\n", wine_dbgstr_w(expected), wine_dbgstr_w(url));

    /* Exact buffer size match. */
    url[0] = 0;
    size = (lstrlenW(expected) + 1) * sizeof(WCHAR);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_URL, url, &size);
    ok(ret, "got %lu\n", GetLastError());
    ok(!wcscmp(url, expected), "expected %s got %s\n", wine_dbgstr_w(expected), wine_dbgstr_w(url));

    ret = WinHttpReceiveResponse(req, NULL);
    ok(ret, "failed to receive response %lu\n", GetLastError());

    url[0] = 0;
    size = sizeof(url);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_URL, url, &size);
    ok(ret, "got %lu\n", GetLastError());
    swprintf(expected, ARRAY_SIZE(expected), L"http://localhost:%u/%s", port, target);
    ok(!wcscmp(url, expected) ||
       broken(!!wcsstr(url, L"redirect-perm")), /* < Win10 */
       "expected %s got %s\n", wine_dbgstr_w(expected), wine_dbgstr_w(url));
    if (wcsstr(url, L"redirect-perm"))
        goto cleanup;

    status = 0xdeadbeef;
    size = sizeof(status);
    ret = WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                              NULL, &status, &size, NULL);
    ok(ret, "failed to get status code %lu\n", GetLastError());
    ok(status == HTTP_STATUS_OK, "got %lu\n", status);

    count = 0;
    ret = WinHttpQueryDataAvailable(req, &count);
    ok(ret, "failed to query data available %lu\n", GetLastError());
    ok(count == 128, "got %lu\n", count);

    len = sizeof(buf);
    count = 0;
    ret = WinHttpReadData(req, buf, len, &count);
    ok(ret, "failed to read data %lu\n", GetLastError());
    ok(count == 128, "got %lu\n", count);

cleanup:
    WinHttpCloseHandle(req);
    WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
}

static void test_websocket(int port)
{
    HINTERNET session, connection, request, socket, socket2;
    DWORD size, len, count, status, index, error, value;
    DWORD_PTR ctx;
    WINHTTP_WEB_SOCKET_BUFFER_TYPE type;
    BOOL broken_buffer_sizes = FALSE;
    WCHAR header[32];
    char buf[128], *large_buf;
    USHORT close_status;
    ULONG64 val64;
    BOOL ret;

    if (!pWinHttpWebSocketCompleteUpgrade)
    {
        win_skip("WinHttpWebSocketCompleteUpgrade not supported\n");
        return;
    }

    session = WinHttpOpen(L"winetest", 0, NULL, NULL, 0);
    ok(session != NULL, "got %lu\n", GetLastError());

    connection = WinHttpConnect(session, L"localhost", port, 0);
    ok(connection != NULL, "got %lu\n", GetLastError());

    request = WinHttpOpenRequest(connection, L"GET", L"/websocket", NULL, NULL, NULL, 0);
    ok(request != NULL, "got %lu\n", GetLastError());

    ret = WinHttpSetOption(request, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, NULL, 0);
    ok(ret, "got %lu\n", GetLastError());

    size = sizeof(header);
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_UPGRADE, NULL, &header, &size, NULL);
    error = GetLastError();
    ok(!ret, "success\n");
    ok(error == ERROR_WINHTTP_INCORRECT_HANDLE_STATE, "got %lu\n", error);

    size = sizeof(header);
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_CONNECTION, NULL, &header, &size, NULL);
    error = GetLastError();
    ok(!ret, "success\n");
    ok(error == ERROR_WINHTTP_INCORRECT_HANDLE_STATE, "got %lu\n", error);

    index = 0;
    size = sizeof(buf);
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM | WINHTTP_QUERY_FLAG_REQUEST_HEADERS,
                              L"Sec-WebSocket-Key", buf, &size, &index);
    error = GetLastError();
    ok(!ret, "success\n");
    ok(error == ERROR_WINHTTP_HEADER_NOT_FOUND, "got %lu\n", error);

    index = 0;
    size = sizeof(buf);
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM | WINHTTP_QUERY_FLAG_REQUEST_HEADERS,
                              L"Sec-WebSocket-Version", buf, &size, &index);
    error = GetLastError();
    ok(!ret, "success\n");
    ok(error == ERROR_WINHTTP_HEADER_NOT_FOUND, "got %lu\n", error);

    ret = WinHttpSendRequest(request, NULL, 0, NULL, 0, 0, 0);
    ok(ret, "got %lu\n", GetLastError());

    size = sizeof(header);
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_UPGRADE, NULL, &header, &size, NULL);
    error = GetLastError();
    ok(!ret, "success\n");
    ok(error == ERROR_WINHTTP_INCORRECT_HANDLE_STATE, "got %lu\n", error);

    size = sizeof(header);
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_CONNECTION, NULL, &header, &size, NULL);
    error = GetLastError();
    ok(!ret, "success\n");
    ok(error == ERROR_WINHTTP_INCORRECT_HANDLE_STATE, "got %lu\n", error);

    index = 0;
    buf[0] = 0;
    size = sizeof(buf);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM | WINHTTP_QUERY_FLAG_REQUEST_HEADERS,
                              L"Sec-WebSocket-Key", buf, &size, &index);
    ok(ret, "got %lu\n", GetLastError());

    index = 0;
    buf[0] = 0;
    size = sizeof(buf);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM | WINHTTP_QUERY_FLAG_REQUEST_HEADERS,
                              L"Sec-WebSocket-Version", buf, &size, &index);
    ok(ret, "got %lu\n", GetLastError());

    ret = WinHttpReceiveResponse(request, NULL);
    ok(ret, "got %lu\n", GetLastError());

    count = 0xdeadbeef;
    ret = WinHttpQueryDataAvailable(request, &count);
    ok(ret, "got %lu\n", GetLastError());
    ok(!count, "got %lu\n", count);

    header[0] = 0;
    size = sizeof(header);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_UPGRADE, NULL, &header, &size, NULL);
    ok(ret, "got %lu\n", GetLastError());
    ok(!wcscmp( header, L"websocket" ), "got %s\n", wine_dbgstr_w(header));

    header[0] = 0;
    size = sizeof(header);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_CONNECTION, NULL, &header, &size, NULL);
    ok(ret, "got %lu\n", GetLastError());
    ok(!wcscmp( header, L"Upgrade" ), "got %s\n", wine_dbgstr_w(header));

    status = 0xdeadbeef;
    size = sizeof(status);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL, &status,
                              &size, NULL);
    ok(ret, "got %lu\n", GetLastError());
    ok(status == HTTP_STATUS_SWITCH_PROTOCOLS, "got %lu\n", status);

    len = 0xdeadbeef;
    size = sizeof(len);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER, NULL, &len,
                              &size, NULL);
    ok(ret, "failure\n");
    ok(len == 4, "got %lu\n", len);

    val64 = 0xdeadbeeffeedcafe;
    size = sizeof(val64) * 2;
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER64, NULL, &val64, &size, NULL);
    ok(ret, "failed unexpectedly %lu\n", GetLastError());
    ok(size == sizeof(val64), "got %lu.\n", size);
    ok(val64 == 4, "request failed unexpectedly %lu\n", status);

    index = 0;
    size = sizeof(buf);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM, L"Sec-WebSocket-Accept", buf, &size, &index);
    ok(ret, "got %lu\n", GetLastError());

    socket = pWinHttpWebSocketCompleteUpgrade(request, 0);
    ok(socket != NULL, "got %lu\n", GetLastError());

    size = sizeof(header);
    ret = WinHttpQueryHeaders(socket, WINHTTP_QUERY_UPGRADE, NULL, &header, &size, NULL);
    error = GetLastError();
    ok(!ret, "success\n");
    ok(error == ERROR_WINHTTP_INCORRECT_HANDLE_TYPE, "got %lu\n", error);

    header[0] = 0;
    size = sizeof(header);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_UPGRADE, NULL, &header, &size, NULL);
    ok(ret, "got %lu\n", GetLastError());
    ok(!wcscmp( header, L"websocket" ), "got %s\n", wine_dbgstr_w(header));

    header[0] = 0;
    size = sizeof(header);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_CONNECTION, NULL, &header, &size, NULL);
    ok(ret, "got %lu\n", GetLastError());
    ok(!wcscmp( header, L"Upgrade" ), "got %s\n", wine_dbgstr_w(header));

    index = 0;
    size = sizeof(buf);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM, L"Sec-WebSocket-Accept", buf, &size, &index);
    ok(ret, "got %lu\n", GetLastError());

    /* sending request again generates new key */
    ret = WinHttpSendRequest(request, NULL, 0, NULL, 0, 0, 0);
    ok(ret, "got %lu\n", GetLastError());

    /* and creates a new websocket */
    socket2 = pWinHttpWebSocketCompleteUpgrade(request, 0);
    ok(socket2 != NULL, "got %lu\n", GetLastError());
    ok(socket2 != socket, "got same socket\n");

    WinHttpCloseHandle(connection);
    /* request handle is still valid */
    size = sizeof(ctx);
    ret = WinHttpQueryOption(request, WINHTTP_OPTION_CONTEXT_VALUE, &ctx, &size);
    ok(ret, "got %lu\n", GetLastError());

    ret = WinHttpCloseHandle(socket2);
    ok(ret, "got %lu\n", GetLastError());

    ret = WinHttpCloseHandle(socket);
    ok(ret, "got %lu\n", GetLastError());

    ret = WinHttpQueryOption(request, WINHTTP_OPTION_CONTEXT_VALUE, &ctx, &size);
    ok(ret, "got %lu\n", GetLastError());

    ret = WinHttpCloseHandle(session);
    ok(ret, "got %lu\n", GetLastError());

    ret = WinHttpQueryOption(request, WINHTTP_OPTION_CONTEXT_VALUE, &ctx, &size);
    ok(ret, "got %lu\n", GetLastError());

    ret = WinHttpCloseHandle(request);
    ok(ret, "got %lu\n", GetLastError());

    session = WinHttpOpen(L"winetest", 0, NULL, NULL, 0);
    ok(session != NULL, "got %lu\n", GetLastError());

    connection = WinHttpConnect(session, L"ws.ifelse.io", 0, 0);
    ok(connection != NULL, "got %lu\n", GetLastError());

    size = 0xdeadbeef;
    ret = WinHttpQueryOption(session, WINHTTP_OPTION_WEB_SOCKET_RECEIVE_BUFFER_SIZE, &value, &size);
    ok(ret, "got %lu\n", GetLastError());
    ok(size == sizeof(DWORD), "got %lu.\n", size);
    ok(value == 32768, "got %lu.\n", value);

    value = 65535;
    ret = WinHttpSetOption(session, WINHTTP_OPTION_WEB_SOCKET_RECEIVE_BUFFER_SIZE, &value, sizeof(DWORD));
    ok(ret, "got %lu\n", GetLastError());

    size = 0xdeadbeef;
    ret = WinHttpQueryOption(session, WINHTTP_OPTION_WEB_SOCKET_SEND_BUFFER_SIZE, &value, &size);
    ok(ret, "got %lu\n", GetLastError());
    ok(size == sizeof(DWORD), "got %lu.\n", size);
    ok(value == 32768, "got %lu.\n", value);

    value = 15;
    ret = WinHttpSetOption(session, WINHTTP_OPTION_WEB_SOCKET_SEND_BUFFER_SIZE, &value, sizeof(DWORD));
    ok(ret, "got %lu\n", GetLastError());

    request = WinHttpOpenRequest(connection, L"GET", L"/", NULL, NULL, NULL, WINHTTP_FLAG_SECURE);
    ok(request != NULL, "got %lu\n", GetLastError());

    size = 0xdeadbeef;
    ret = WinHttpQueryOption(session, WINHTTP_OPTION_WEB_SOCKET_RECEIVE_BUFFER_SIZE, &value, &size);
    ok(ret, "got %lu\n", GetLastError());
    ok(size == sizeof(DWORD), "got %lu.\n", size);
    ok(value == 65535 || broken( value == WINHTTP_OPTION_WEB_SOCKET_RECEIVE_BUFFER_SIZE ) /* Win8 */, "got %lu.\n", value);
    if (value == WINHTTP_OPTION_WEB_SOCKET_RECEIVE_BUFFER_SIZE)
        broken_buffer_sizes = TRUE;

    size = 0xdeadbeef;
    ret = WinHttpQueryOption(request, WINHTTP_OPTION_WEB_SOCKET_RECEIVE_BUFFER_SIZE, &value, &size);
    ok(ret, "got %lu\n", GetLastError());
    ok(size == sizeof(DWORD), "got %lu.\n", size);
    ok(value == 65535 || broken( value == WINHTTP_OPTION_WEB_SOCKET_RECEIVE_BUFFER_SIZE ), "got %lu.\n", value);

    value = 1048576;
    ret = WinHttpSetOption(request, WINHTTP_OPTION_WEB_SOCKET_RECEIVE_BUFFER_SIZE, &value, sizeof(DWORD));
    ok(ret, "got %lu\n", GetLastError());

    size = 0xdeadbeef;
    ret = WinHttpQueryOption(session, WINHTTP_OPTION_WEB_SOCKET_RECEIVE_BUFFER_SIZE, &value, &size);
    ok(ret, "got %lu\n", GetLastError());
    ok(size == sizeof(DWORD), "got %lu.\n", size);
    ok(value == 65535 || broken( value == WINHTTP_OPTION_WEB_SOCKET_RECEIVE_BUFFER_SIZE ) /* Win8 */, "got %lu.\n", value);

    size = 0xdeadbeef;
    ret = WinHttpQueryOption(request, WINHTTP_OPTION_WEB_SOCKET_RECEIVE_BUFFER_SIZE, &value, &size);
    ok(ret, "got %lu\n", GetLastError());
    ok(size == sizeof(DWORD), "got %lu.\n", size);
    ok(value == 1048576, "got %lu.\n", value);

    size = 0xdeadbeef;
    ret = WinHttpQueryOption(connection, WINHTTP_OPTION_WEB_SOCKET_RECEIVE_BUFFER_SIZE, &value, &size);
    ok(!ret, "got %d\n", ret);
    todo_wine ok(GetLastError() == ERROR_WINHTTP_INCORRECT_HANDLE_TYPE, "got %lu\n", GetLastError());

    size = 0xdeadbeef;
    ret = WinHttpQueryOption(request, WINHTTP_OPTION_WEB_SOCKET_SEND_BUFFER_SIZE, &value, &size);
    ok(ret, "got %lu\n", GetLastError());
    ok(size == sizeof(DWORD), "got %lu.\n", size);
    ok(value == 15 || broken( value == WINHTTP_OPTION_WEB_SOCKET_SEND_BUFFER_SIZE ) /* Win8 */, "got %lu.\n", value);

    size = sizeof(value);
    ret = WinHttpQueryOption(session, WINHTTP_OPTION_WEB_SOCKET_KEEPALIVE_INTERVAL, &value, &size);
    ok(!ret, "got %d\n", ret);
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "got %lu\n", GetLastError());

    size = sizeof(value);
    ret = WinHttpQueryOption(request, WINHTTP_OPTION_WEB_SOCKET_KEEPALIVE_INTERVAL, &value, &size);
    ok(!ret, "got %d\n", ret);
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "got %lu\n", GetLastError());

    value = 20000;
    ret = WinHttpSetOption(request, WINHTTP_OPTION_WEB_SOCKET_KEEPALIVE_INTERVAL, &value, sizeof(DWORD));
    ok(!ret, "got %d\n", ret);
    todo_wine ok(GetLastError() == ERROR_WINHTTP_INCORRECT_HANDLE_TYPE, "got %lu\n", GetLastError());

    ret = WinHttpSetOption(request, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, NULL, 0);
    ok(ret, "got %lu\n", GetLastError());

    if (!broken_buffer_sizes)
    {
        /* Fails because we have a too small send buffer size set, but is different on Win8. */
        ret = WinHttpSendRequest(request, NULL, 0, NULL, 0, 0, 0);
        ok(!ret, "got %d\n", ret);
        ok(GetLastError() == ERROR_NOT_ENOUGH_MEMORY, "got %lu\n", GetLastError());
    }

    value = 16;
    ret = WinHttpSetOption(request, WINHTTP_OPTION_WEB_SOCKET_SEND_BUFFER_SIZE, &value, sizeof(DWORD));
    ok(ret, "got %lu\n", GetLastError());

    ret = WinHttpSendRequest(request, NULL, 0, NULL, 0, 0, 0);
    ok(ret, "got %lu\n", GetLastError());

    value = 15;
    ret = WinHttpSetOption(request, WINHTTP_OPTION_WEB_SOCKET_SEND_BUFFER_SIZE, &value, sizeof(DWORD));
    ok(ret, "got %lu\n", GetLastError());

    ret = WinHttpReceiveResponse(request, NULL);
    ok(ret, "got %lu\n", GetLastError());

    status = 0xdeadbeef;
    size = sizeof(status);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL, &status,
                              &size, NULL);
    ok(ret, "got %lu\n", GetLastError());
    ok(status == HTTP_STATUS_SWITCH_PROTOCOLS, "got %lu\n", status);

    socket = pWinHttpWebSocketCompleteUpgrade(request, 0);
    ok(socket != NULL, "got %lu\n", GetLastError());

    size = sizeof(value);
    ret = WinHttpQueryOption(socket, WINHTTP_OPTION_WEB_SOCKET_RECEIVE_BUFFER_SIZE, &value, &size);
    ok(!ret, "got %d\n", ret);
    todo_wine ok(GetLastError() == ERROR_WINHTTP_INCORRECT_HANDLE_TYPE, "got %lu\n", GetLastError());

    value = 65535;
    ret = WinHttpSetOption(socket, WINHTTP_OPTION_WEB_SOCKET_RECEIVE_BUFFER_SIZE, &value, sizeof(DWORD));
    ok(!ret, "got %d\n", ret);
    todo_wine ok(GetLastError() == ERROR_WINHTTP_INCORRECT_HANDLE_TYPE, "got %lu\n", GetLastError());

    ret = WinHttpSetOption(socket, WINHTTP_OPTION_WEB_SOCKET_SEND_BUFFER_SIZE, &value, sizeof(DWORD));
    ok(!ret, "got %d\n", ret);
    todo_wine ok(GetLastError() == ERROR_WINHTTP_INCORRECT_HANDLE_TYPE, "got %lu\n", GetLastError());

    value = 20000;
    ret = WinHttpSetOption(socket, WINHTTP_OPTION_WEB_SOCKET_KEEPALIVE_INTERVAL, &value, 2);
    ok(!ret, "got %d\n", ret);
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "got %lu\n", GetLastError());

    value = 20000;
    ret = WinHttpSetOption(socket, WINHTTP_OPTION_WEB_SOCKET_KEEPALIVE_INTERVAL, &value, sizeof(DWORD) * 2);
    ok(!ret, "got %d\n", ret);
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "got %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    value = 20000;
    ret = WinHttpSetOption(socket, WINHTTP_OPTION_WEB_SOCKET_KEEPALIVE_INTERVAL, &value, sizeof(DWORD));
    ok(ret, "got %lu\n", GetLastError());
    ok(!GetLastError(), "got %lu\n", GetLastError());

    size = sizeof(value);
    ret = WinHttpQueryOption(socket, WINHTTP_OPTION_WEB_SOCKET_KEEPALIVE_INTERVAL, &value, &size);
    ok(!ret, "got %d\n", ret);
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "got %lu\n", GetLastError());

    size = 0;
    ret = WinHttpQueryOption(socket, WINHTTP_OPTION_WEB_SOCKET_KEEPALIVE_INTERVAL, NULL, &size);
    ok(!ret, "got %d\n", ret);
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "got %lu\n", GetLastError());

    value = 10000;
    ret = WinHttpSetOption(socket, WINHTTP_OPTION_WEB_SOCKET_KEEPALIVE_INTERVAL, &value, sizeof(DWORD));
    ok(!ret, "got %d\n", ret);
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "got %lu\n", GetLastError());

    value = 10000;
    ret = WinHttpSetOption(socket, WINHTTP_OPTION_WEB_SOCKET_KEEPALIVE_INTERVAL, &value, 2);
    ok(!ret, "got %d\n", ret);
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "got %lu\n", GetLastError());

    buf[0] = 0;
    count = 0;
    type = 0xdeadbeef;
    error = pWinHttpWebSocketReceive(socket, buf, sizeof(buf), &count, &type);
    ok(!error, "got %lu\n", error);
    ok(buf[0] == 'R', "got %c\n", buf[0]);
    ok(count, "got zero count\n");
    ok(type == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE, "got %u\n", type);

    error = pWinHttpWebSocketSend(socket, WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE, NULL, 1);
    ok(error == ERROR_INVALID_PARAMETER, "got %lu\n", error);

    large_buf = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(buf) * 2);
    memcpy(large_buf, "hello", sizeof("hello"));
    memcpy(large_buf + sizeof(buf), "world", sizeof("world"));
    error = pWinHttpWebSocketSend(socket, WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE, large_buf, sizeof(buf) * 2);
    ok(!error, "got %lu\n", error);
    HeapFree(GetProcessHeap(), 0, large_buf);

    error = pWinHttpWebSocketReceive(socket, NULL, 0, NULL, NULL);
    ok(error == ERROR_INVALID_PARAMETER, "got %lu\n", error);

    error = pWinHttpWebSocketReceive(socket, buf, 0, NULL, NULL);
    ok(error == ERROR_INVALID_PARAMETER, "got %lu\n", error);

    error = pWinHttpWebSocketReceive(socket, NULL, 1, NULL, NULL);
    ok(error == ERROR_INVALID_PARAMETER, "got %lu\n", error);

    buf[0] = 0;
    count = 0;
    type = 0xdeadbeef;
    error = pWinHttpWebSocketReceive(socket, buf, sizeof(buf), &count, &type);
    ok(!error, "got %lu\n", error);
    ok(buf[0] == 'h', "got %c\n", buf[0]);
    ok(count == sizeof(buf), "got %lu\n", count);
    ok(type == WINHTTP_WEB_SOCKET_BINARY_FRAGMENT_BUFFER_TYPE, "got %u\n", type);

    buf[0] = 0;
    count = 0;
    type = 0xdeadbeef;
    error = pWinHttpWebSocketReceive(socket, buf, sizeof(buf), &count, &type);
    ok(!error, "got %lu\n", error);
    ok(buf[0] == 'w', "got %c\n", buf[0]);
    ok(count == sizeof(buf), "got %lu\n", count);
    ok(type == WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE, "got %u\n", type);

    error = pWinHttpWebSocketShutdown(socket, WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS, NULL, 1);
    ok(error == ERROR_INVALID_PARAMETER, "got %lu\n", error);

    error = pWinHttpWebSocketShutdown(socket, WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS, buf, sizeof(buf));
    ok(error == ERROR_INVALID_PARAMETER, "got %lu\n", error);

    error = pWinHttpWebSocketShutdown(socket, WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS, (void *)"success",
                                      sizeof("success"));
    ok(!error, "got %lu\n", error);

    error = pWinHttpWebSocketClose(socket, WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS, NULL, 1);
    ok(error == ERROR_INVALID_PARAMETER, "got %lu\n", error);

    error = pWinHttpWebSocketClose(socket, WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS, buf, sizeof(buf));
    ok(error == ERROR_INVALID_PARAMETER, "got %lu\n", error);

    error = pWinHttpWebSocketClose(socket, WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS, (void *)"success2",
                                   sizeof("success2"));
    ok(!error, "got %lu\n", error);

    error = pWinHttpWebSocketQueryCloseStatus(socket, NULL, NULL, 0, NULL);
    ok(error == ERROR_INVALID_PARAMETER, "got %lu\n", error);

    error = pWinHttpWebSocketQueryCloseStatus(socket, &close_status, NULL, 0, NULL);
    ok(error == ERROR_INVALID_PARAMETER, "got %lu\n", error);

    error = pWinHttpWebSocketQueryCloseStatus(socket, &close_status, buf, 0, NULL);
    ok(error == ERROR_INVALID_PARAMETER, "got %lu\n", error);

    error = pWinHttpWebSocketQueryCloseStatus(socket, &close_status, buf, sizeof(buf), NULL);
    ok(error == ERROR_INVALID_PARAMETER, "got %lu\n", error);

    error = pWinHttpWebSocketQueryCloseStatus(socket, NULL, NULL, 0, &len);
    ok(error == ERROR_INVALID_PARAMETER, "got %lu\n", error);

    len = 0xdeadbeef;
    error = pWinHttpWebSocketQueryCloseStatus(socket, &close_status, NULL, 0, &len);
    ok(!error, "got %lu\n", error);
    ok(!len, "got %lu\n", len);

    error = pWinHttpWebSocketQueryCloseStatus(socket, &close_status, NULL, 1, &len);
    ok(error == ERROR_INVALID_PARAMETER, "got %lu\n", error);

    close_status = 0xdead;
    len = 0xdeadbeef;
    memset(buf, 0, sizeof(buf));
    error = pWinHttpWebSocketQueryCloseStatus(socket, &close_status, buf, sizeof(buf), &len);
    ok(!error, "got %lu\n", error);
    ok(close_status == 1000, "got %d\n", close_status);
    ok(!len, "got %lu\n", len);

    WinHttpCloseHandle(socket);
    WinHttpCloseHandle(request);
    WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
}

static void test_not_modified(int port)
{
    BOOL ret;
    HINTERNET session, request, connection;
    DWORD index, len, status, size, start = GetTickCount();
    SYSTEMTIME st;
    WCHAR today[(sizeof(L"If-Modified-Since: ") + WINHTTP_TIME_FORMAT_BUFSIZE)/sizeof(WCHAR) + 3], buffer[32];

    memcpy(today, L"If-Modified-Since: ", sizeof(L"If-Modified-Since: "));
    GetSystemTime(&st);
    WinHttpTimeFromSystemTime(&st, &today[ARRAY_SIZE(L"If-Modified-Since: ") - 1]);

    session = WinHttpOpen(L"winetest", WINHTTP_ACCESS_TYPE_NO_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    ok(session != NULL, "WinHttpOpen failed: %lu\n", GetLastError());

    connection = WinHttpConnect(session, L"localhost", port, 0);
    ok(connection != NULL, "WinHttpConnect failed: %lu\n", GetLastError());

    request = WinHttpOpenRequest(connection, NULL, L"/not_modified", NULL, WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_BYPASS_PROXY_CACHE);
    ok(request != NULL, "WinHttpOpenrequest failed: %lu\n", GetLastError());

    ret = WinHttpSendRequest(request, today, 0, NULL, 0, 0, 0);
    ok(ret, "WinHttpSendRequest failed: %lu\n", GetLastError());

    ret = WinHttpReceiveResponse(request, NULL);
    ok(ret, "WinHttpReceiveResponse failed: %lu\n", GetLastError());

    index = 0;
    len = sizeof(buffer);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM | WINHTTP_QUERY_FLAG_REQUEST_HEADERS,
                              L"If-Modified-Since", buffer, &len, &index);
    ok(ret, "failed to get header %lu\n", GetLastError());

    status = 0xdeadbeef;
    size = sizeof(status);
    ret = WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,
                              NULL, &status, &size, NULL);
    ok(ret, "WinHttpQueryHeaders failed: %lu\n", GetLastError());
    ok(status == HTTP_STATUS_NOT_MODIFIED, "got %lu\n", status);

    size = 0xdeadbeef;
    ret = WinHttpQueryDataAvailable(request, &size);
    ok(ret, "WinHttpQueryDataAvailable failed: %lu\n", GetLastError());
    ok(!size, "got %lu\n", size);

    WinHttpCloseHandle(request);
    WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
    start = GetTickCount() - start;
    ok(start <= 2000, "Expected less than 2 seconds for the test, got %lu ms\n", start);
}

static void test_bad_header( int port )
{
    static const WCHAR expected_headers[] =
    {
        L"HTTP/1.1 200 OK\r\n"
        L"Server: winetest\r\n"
        L"SpaceAfterHdr: bad\r\n"
        L"OkHdr: ok\r\n"
        L"\r\n"
    };

    HINTERNET ses, con, req;
    WCHAR buffer[512];
    DWORD index, len;
    unsigned int i;
    BOOL ret;

    static const WCHAR bad_headers[] =
        L"Content-Type: text/html\n\r"
        L"Test1: Value1\n"
        L"Test2: Value2\n\n\n"
        L"Test3: Value3\r\r\r"
        L"Test4: Value4\r\n\r\n"
        L"Cookie: 111";

    static const struct
    {
        const WCHAR *header;
        const WCHAR *value;
    }
    header_tests[] =
    {
        {L"Content-Type", L"text/html"},
        {L"Test1", L"Value1"},
        {L"Test2", L"Value2"},
        {L"Test3", L"Value3"},
        {L"Test4", L"Value4"},
        {L"Cookie", L"111"},
    };

    ses = WinHttpOpen( L"winetest", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0 );
    ok( ses != NULL, "failed to open session %lu\n", GetLastError() );

    con = WinHttpConnect( ses, L"localhost", port, 0 );
    ok( con != NULL, "failed to open a connection %lu\n", GetLastError() );

    req = WinHttpOpenRequest( con, L"POST", L"/bad_headers", NULL, NULL, NULL, 0 );
    ok( req != NULL, "failed to open a request %lu\n", GetLastError() );

    ret = WinHttpAddRequestHeaders( req, bad_headers, ~0u, WINHTTP_ADDREQ_FLAG_ADD );
    ok( ret, "failed to add header %lu\n", GetLastError() );

    for (i = 0; i < ARRAY_SIZE(header_tests); ++i)
    {
        index = 0;
        buffer[0] = 0;
        len = sizeof(buffer);
        ret = WinHttpQueryHeaders( req, WINHTTP_QUERY_CUSTOM | WINHTTP_QUERY_FLAG_REQUEST_HEADERS,
                                   header_tests[i].header, buffer, &len, &index );
        ok( ret, "header %s: failed to query headers %lu\n", debugstr_w(header_tests[i].header), GetLastError() );
        ok( !wcscmp( buffer, header_tests[i].value ), "header %s: got %s\n",
            debugstr_w(header_tests[i].header), debugstr_w(buffer) );
        ok( index == 1, "header %s: index = %lu\n", debugstr_w(header_tests[i].header), index );
    }

    ret = WinHttpSendRequest( req, L"Test5: Value5\rTest6: Value6", ~0u, NULL, 0, 0, 0 );
    ok( ret, "failed to send request %lu\n", GetLastError() );

    ret = WinHttpReceiveResponse( req, NULL );
    ok( ret, "failed to receive response %lu\n", GetLastError() );

    len = sizeof(buffer);
    ret = WinHttpQueryHeaders( req, WINHTTP_QUERY_CUSTOM, L"OkHdr", buffer, &len, WINHTTP_NO_HEADER_INDEX );
    ok( ret, "got error %lu.\n", GetLastError() );

    len = sizeof(buffer);
    ret = WinHttpQueryHeaders( req, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, buffer, &len, WINHTTP_NO_HEADER_INDEX );
    ok( ret, "got error %lu.\n", GetLastError() );
    ok( !wcscmp( buffer, expected_headers ), "got %s.\n", debugstr_w(buffer) );

    len = sizeof(buffer);
    ret = WinHttpQueryHeaders( req, WINHTTP_QUERY_CUSTOM, L"SpaceAfterHdr", buffer, &len, WINHTTP_NO_HEADER_INDEX );
    ok( ret, "got error %lu.\n", GetLastError() );
    ok( !wcscmp( buffer, L"bad" ), "got %s.\n", debugstr_w(buffer) );

    WinHttpCloseHandle( req );
    WinHttpCloseHandle( con );
    WinHttpCloseHandle( ses );
}

static void test_multiple_reads(int port)
{
    HINTERNET ses, con, req;
    DWORD total_len = 0;
    BOOL ret;

    ses = WinHttpOpen(L"winetest", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0);
    ok(ses != NULL, "failed to open session %lu\n", GetLastError());

    con = WinHttpConnect(ses, L"localhost", port, 0);
    ok(con != NULL, "failed to open a connection %lu\n", GetLastError());

    req = WinHttpOpenRequest(con, NULL, L"big", NULL, NULL, NULL, 0);
    ok(req != NULL, "failed to open a request %lu\n", GetLastError());

    ret = WinHttpSendRequest(req, NULL, 0, NULL, 0, 0, 0);
    ok(ret, "failed to send request %lu\n", GetLastError());

    ret = WinHttpReceiveResponse(req, NULL);
    ok(ret == TRUE, "expected success\n");

    for (;;)
    {
        DWORD len = 0xdeadbeef;
        ret = WinHttpQueryDataAvailable( req, &len );
        ok( ret, "WinHttpQueryDataAvailable failed with error %lu\n", GetLastError() );
        if (ret) ok( len != 0xdeadbeef, "WinHttpQueryDataAvailable return wrong length\n" );
        if (len)
        {
            DWORD bytes_read;
            char *buf = HeapAlloc( GetProcessHeap(), 0, len + 1 );

            ret = WinHttpReadData( req, buf, len, &bytes_read );
            ok(ret, "WinHttpReadData failed: %lu\n", GetLastError());
            ok( len == bytes_read, "only got %lu of %lu available\n", bytes_read, len );

            HeapFree( GetProcessHeap(), 0, buf );
            if (!bytes_read) break;
            total_len += bytes_read;
        }
        if (!len) break;
    }
    ok(total_len == BIG_BUFFER_LEN, "got wrong length: %lu\n", total_len);

    WinHttpCloseHandle(req);
    WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
}

static void test_cookies( int port )
{
    HINTERNET ses, con, req;
    DWORD status, size;
    BOOL ret;

    ses = WinHttpOpen( L"winetest", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0 );
    ok( ses != NULL, "failed to open session %lu\n", GetLastError() );

    con = WinHttpConnect( ses, L"localhost", port, 0 );
    ok( con != NULL, "failed to open a connection %lu\n", GetLastError() );

    req = WinHttpOpenRequest( con, NULL, L"/cookie", NULL, NULL, NULL, 0 );
    ok( req != NULL, "failed to open a request %lu\n", GetLastError() );

    ret = WinHttpSendRequest( req, NULL, 0, NULL, 0, 0, 0 );
    ok( ret, "failed to send request %lu\n", GetLastError() );

    ret = WinHttpReceiveResponse( req, NULL );
    ok( ret, "failed to receive response %lu\n", GetLastError() );

    status = 0xdeadbeef;
    size = sizeof(status);
    ret = WinHttpQueryHeaders( req, WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER, NULL, &status, &size, NULL );
    ok( ret, "failed to query status code %lu\n", GetLastError() );
    ok( status == HTTP_STATUS_OK, "request failed unexpectedly %lu\n", status );

    WinHttpCloseHandle( req );

    req = WinHttpOpenRequest( con, NULL, L"/cookie2", NULL, NULL, NULL, 0 );
    ok( req != NULL, "failed to open a request %lu\n", GetLastError() );

    ret = WinHttpSendRequest( req, NULL, 0, NULL, 0, 0, 0 );
    ok( ret, "failed to send request %lu\n", GetLastError() );

    ret = WinHttpReceiveResponse( req, NULL );
    ok( ret, "failed to receive response %lu\n", GetLastError() );

    status = 0xdeadbeef;
    size = sizeof(status);
    ret = WinHttpQueryHeaders( req, WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER, NULL, &status, &size, NULL );
    ok( ret, "failed to query status code %lu\n", GetLastError() );
    ok( status == HTTP_STATUS_OK, "request failed unexpectedly %lu\n", status );

    WinHttpCloseHandle( req );
    WinHttpCloseHandle( con );

    con = WinHttpConnect( ses, L"localhost", port, 0 );
    ok( con != NULL, "failed to open a connection %lu\n", GetLastError() );

    req = WinHttpOpenRequest( con, NULL, L"/cookie2", NULL, NULL, NULL, 0 );
    ok( req != NULL, "failed to open a request %lu\n", GetLastError() );

    ret = WinHttpSendRequest( req, NULL, 0, NULL, 0, 0, 0 );
    ok( ret, "failed to send request %lu\n", GetLastError() );

    ret = WinHttpReceiveResponse( req, NULL );
    ok( ret, "failed to receive response %lu\n", GetLastError() );

    status = 0xdeadbeef;
    size = sizeof(status);
    ret = WinHttpQueryHeaders( req, WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER, NULL, &status, &size, NULL );
    ok( ret, "failed to query status code %lu\n", GetLastError() );
    ok( status == HTTP_STATUS_OK, "request failed unexpectedly %lu\n", status );

    WinHttpCloseHandle( req );

    req = WinHttpOpenRequest( con, NULL, L"/cookie3", NULL, NULL, NULL, 0 );
    ok( req != NULL, "failed to open a request %lu\n", GetLastError() );
    ret = WinHttpSendRequest( req, L"Cookie: name=value2\r\n", ~0u, NULL, 0, 0, 0 );
    ok( ret, "failed to send request %lu\n", GetLastError() );

    ret = WinHttpReceiveResponse( req, NULL );
    ok( ret, "failed to receive response %lu\n", GetLastError() );

    status = 0xdeadbeef;
    size = sizeof(status);
    ret = WinHttpQueryHeaders( req, WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER, NULL, &status, &size, NULL );
    ok( ret, "failed to query status code %lu\n", GetLastError() );
    ok( status == HTTP_STATUS_OK || broken(status == HTTP_STATUS_BAD_REQUEST), "request failed unexpectedly %lu\n", status );

    WinHttpCloseHandle( req );
    WinHttpCloseHandle( con );
    WinHttpCloseHandle( ses );

    ses = WinHttpOpen( L"winetest", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0 );
    ok( ses != NULL, "failed to open session %lu\n", GetLastError() );

    con = WinHttpConnect( ses, L"localhost", port, 0 );
    ok( con != NULL, "failed to open a connection %lu\n", GetLastError() );

    req = WinHttpOpenRequest( con, NULL, L"/cookie2", NULL, NULL, NULL, 0 );
    ok( req != NULL, "failed to open a request %lu\n", GetLastError() );

    ret = WinHttpSendRequest( req, NULL, 0, NULL, 0, 0, 0 );
    ok( ret, "failed to send request %lu\n", GetLastError() );

    ret = WinHttpReceiveResponse( req, NULL );
    ok( ret, "failed to receive response %lu\n", GetLastError() );

    status = 0xdeadbeef;
    size = sizeof(status);
    ret = WinHttpQueryHeaders( req, WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER, NULL, &status, &size, NULL );
    ok( ret, "failed to query status code %lu\n", GetLastError() );
    ok( status == HTTP_STATUS_BAD_REQUEST, "request failed unexpectedly %lu\n", status );

    WinHttpCloseHandle( req );
    WinHttpCloseHandle( con );
    WinHttpCloseHandle( ses );

    ses = WinHttpOpen( L"winetest", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0 );
    ok( ses != NULL, "failed to open session %lu\n", GetLastError() );

    con = WinHttpConnect( ses, L"localhost", port, 0 );
    ok( con != NULL, "failed to open a connection %lu\n", GetLastError() );

    req = WinHttpOpenRequest( con, NULL, L"/cookie4", NULL, NULL, NULL, 0 );
    ok( req != NULL, "failed to open a request %lu\n", GetLastError() );

    ret = WinHttpSendRequest( req, NULL, 0, NULL, 0, 0, 0 );
    ok( ret, "failed to send request %lu\n", GetLastError() );

    ret = WinHttpReceiveResponse( req, NULL );
    ok( ret, "failed to receive response %lu\n", GetLastError() );

    status = 0xdeadbeef;
    size = sizeof(status);
    ret = WinHttpQueryHeaders( req, WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER, NULL, &status, &size, NULL );
    ok( ret, "failed to query status code %lu\n", GetLastError() );
    ok( status == HTTP_STATUS_OK, "request failed unexpectedly %lu\n", status );
    WinHttpCloseHandle( req );

    req = WinHttpOpenRequest( con, NULL, L"/cookie5", NULL, NULL, NULL, 0 );
    ok( req != NULL, "failed to open a request %lu\n", GetLastError() );

    ret = WinHttpSendRequest( req, NULL, 0, NULL, 0, 0, 0 );
    ok( ret, "failed to send request %lu\n", GetLastError() );

    ret = WinHttpReceiveResponse( req, NULL );
    ok( ret, "failed to receive response %lu\n", GetLastError() );

    status = 0xdeadbeef;
    size = sizeof(status);
    ret = WinHttpQueryHeaders( req, WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER, NULL, &status, &size, NULL );
    ok( ret, "failed to query status code %lu\n", GetLastError() );
    todo_wine ok( status == HTTP_STATUS_BAD_REQUEST, "request failed unexpectedly %lu\n", status );

    WinHttpCloseHandle( req );
    WinHttpCloseHandle( con );
    WinHttpCloseHandle( ses );
}

static void do_request( HINTERNET con, const WCHAR *obj, DWORD flags )
{
    HINTERNET req;
    DWORD status, size;
    BOOL ret;

    req = WinHttpOpenRequest( con, NULL, obj, NULL, NULL, NULL, flags );
    ok( req != NULL, "failed to open a request %lu\n", GetLastError() );

    ret = WinHttpSendRequest( req, NULL, 0, NULL, 0, 0, 0 );
    ok( ret, "failed to send request %lu\n", GetLastError() );

    ret = WinHttpReceiveResponse( req, NULL );
    ok( ret, "failed to receive response %lu\n", GetLastError() );

    status = 0xdeadbeef;
    size = sizeof(status);
    ret = WinHttpQueryHeaders( req, WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER, NULL, &status, &size, NULL );
    ok( ret, "failed to query status code %lu\n", GetLastError() );
    ok( status == HTTP_STATUS_OK, "request %s with flags %#lx failed %lu\n", wine_dbgstr_w(obj), flags, status );
    WinHttpCloseHandle( req );
}

static void test_request_path_escapes( int port )
{
    static const WCHAR objW[] =
        {'/','e','s','c','a','p','e','\r','\n',0x1f,0x7f,'<',' ','%','o','n','e','?',0x1f,0x7f,' ','!','"','#',
         '$','%','&','\'','(',')','*','+',',','-','.','/',':',';','<','=','>','?','@','[','\\',']','^','_','`',
         '{','|','}','~','\r','\n',0};
    static const WCHAR obj2W[] =
        {'/','e','s','c','a','p','e','\r','\n',0x1f,0x7f,'<',' ','%','t','w','o','?',0x1f,0x7f,' ','!','"','#',
         '$','%','&','\'','(',')','*','+',',','-','.','/',':',';','<','=','>','?','@','[','\\',']','^','_','`',
         '{','|','}','~','\r','\n',0};
    static const WCHAR obj3W[] =
        {'/','e','s','c','a','p','e','\r','\n',0x1f,0x7f,'<',' ','%','t','h','r','e','e','?',0x1f,0x7f,' ','!',
         '"','#','$','%','&','\'','(',')','*','+',',','-','.','/',':',';','<','=','>','?','@','[','\\',']','^',
         '_','`','{','|','}','~','\r','\n',0};
    static const WCHAR obj4W[] =
        {'/','e','s','c','a','p','e','\r','\n',0x1f,0x7f,'<',' ','%','f','o','u','r','?',0x1f,0x7f,' ','!','"',
         '#','$','%','&','\'','(',')','*','+',',','-','.','/',':',';','<','=','>','?','@','[','\\',']','^','_',
         '`','{','|','}','~','\r','\n',0};
    static const WCHAR obj5W[] =
        {'/','e','s','c','a','p','e','&','t','e','x','t','=','o','n','e',0x80,0x7f,0x7e,0};
    static const WCHAR obj6W[] =
        {'/','e','s','c','a','p','e','&','t','e','x','t','=','t','w','o',0x80,0x7f,0x7e,0};
    static const WCHAR obj7W[] =
        {'/','e','s','c','a','p','e','&','t','e','x','t','=',0x541b,0x306e,0x540d,0x306f,0};
    HINTERNET ses, con;

    ses = WinHttpOpen( L"winetest", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0 );
    ok( ses != NULL, "failed to open session %lu\n", GetLastError() );

    con = WinHttpConnect( ses, L"localhost", port, 0 );
    ok( con != NULL, "failed to open a connection %lu\n", GetLastError() );

    do_request( con, objW, 0 );
    do_request( con, obj2W, WINHTTP_FLAG_ESCAPE_PERCENT );
    do_request( con, obj3W, WINHTTP_FLAG_ESCAPE_DISABLE );
    do_request( con, obj4W, WINHTTP_FLAG_ESCAPE_DISABLE_QUERY );
    do_request( con, obj5W, 0 );
    do_request( con, obj6W, WINHTTP_FLAG_ESCAPE_DISABLE );
    do_request( con, obj7W, WINHTTP_FLAG_ESCAPE_DISABLE );

    WinHttpCloseHandle( con );
    WinHttpCloseHandle( ses );
}

static void test_connection_info( int port )
{
    HINTERNET ses, con, req;
    WINHTTP_CONNECTION_INFO info;
    DWORD size, error;
    BOOL ret;

    ses = WinHttpOpen( L"winetest", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0 );
    ok( ses != NULL, "failed to open session %lu\n", GetLastError() );

    con = WinHttpConnect( ses, L"localhost", port, 0 );
    ok( con != NULL, "failed to open a connection %lu\n", GetLastError() );

    req = WinHttpOpenRequest( con, NULL, L"/basic", NULL, NULL, NULL, 0 );
    ok( req != NULL, "failed to open a request %lu\n", GetLastError() );

    size = sizeof(info);
    SetLastError( 0xdeadbeef );
    ret = WinHttpQueryOption( req, WINHTTP_OPTION_CONNECTION_INFO, &info, &size );
    error = GetLastError();
    if (!ret && error == ERROR_INVALID_PARAMETER)
    {
        win_skip( "WINHTTP_OPTION_CONNECTION_INFO not supported\n" );
        return;
    }
    ok( !ret, "unexpected success\n" );
    ok( error == ERROR_WINHTTP_INCORRECT_HANDLE_STATE, "got %lu\n", error );

    ret = WinHttpSendRequest( req, NULL, 0, NULL, 0, 0, 0 );
    ok( ret, "failed to send request %lu\n", GetLastError() );

    size = 0;
    SetLastError( 0xdeadbeef );
    ret = WinHttpQueryOption( req, WINHTTP_OPTION_CONNECTION_INFO, &info, &size );
    error = GetLastError();
    ok( !ret, "unexpected success\n" );
    ok( error == ERROR_INSUFFICIENT_BUFFER, "got %lu\n", error );

    size = sizeof(info);
    memset( &info, 0, sizeof(info) );
    ret = WinHttpQueryOption( req, WINHTTP_OPTION_CONNECTION_INFO, &info, &size );
    ok( ret, "failed to retrieve connection info %lu\n", GetLastError() );
    ok( info.cbSize == sizeof(info) || info.cbSize == sizeof(info) - sizeof(info.cbSize) /* Win7 */, "wrong size %lu\n", info.cbSize );

    ret = WinHttpReceiveResponse( req, NULL );
    ok( ret, "failed to receive response %lu\n", GetLastError() );

    size = sizeof(info);
    memset( &info, 0, sizeof(info) );
    ret = WinHttpQueryOption( req, WINHTTP_OPTION_CONNECTION_INFO, &info, &size );
    ok( ret, "failed to retrieve connection info %lu\n", GetLastError() );
    ok( info.cbSize == sizeof(info) || info.cbSize == sizeof(info) - sizeof(info.cbSize) /* Win7 */, "wrong size %lu\n", info.cbSize );

    WinHttpCloseHandle( req );
    WinHttpCloseHandle( con );
    WinHttpCloseHandle( ses );
}

static void test_passport_auth( int port )
{
    static const WCHAR headersW[] =
        L"HTTP/1.1 401 Found\r\nContent-Length: 0\r\nLocation: /\r\nWWW-Authenticate: Passport1.4\r\n\r\n";
    HINTERNET ses, con, req;
    DWORD status, size, option, err;
    WCHAR buf[128];
    BOOL ret;

    ses = WinHttpOpen( L"winetest", 0, NULL, NULL, 0 );
    ok( ses != NULL, "got %lu\n", GetLastError() );

    option = WINHTTP_ENABLE_PASSPORT_AUTH;
    ret = WinHttpSetOption( ses, WINHTTP_OPTION_CONFIGURE_PASSPORT_AUTH, &option, sizeof(option) );
    ok( ret, "got %lu\n", GetLastError() );

    con = WinHttpConnect( ses, L"localhost", port, 0 );
    ok( con != NULL, "got %lu\n", GetLastError() );

    req = WinHttpOpenRequest( con, NULL, L"/passport", NULL, NULL, NULL, 0 );
    ok( req != NULL, "got %lu\n", GetLastError() );

    ret = WinHttpSendRequest( req, NULL, 0, NULL, 0, 0, 0 );
    ok( ret, "got %lu\n", GetLastError() );

    ret = WinHttpReceiveResponse( req, NULL );
    err = GetLastError();
    ok( ret || broken(!ret && err == ERROR_WINHTTP_INVALID_SERVER_RESPONSE ), "got %lu\n", err );
    if (!ret)
    {
        win_skip("no support for Passport redirects\n");
        goto cleanup;
    }

    status = 0xdeadbeef;
    size = sizeof(status);
    ret = WinHttpQueryHeaders( req, WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER, NULL, &status, &size, NULL );
    ok( ret, "got %lu\n", GetLastError() );
    ok( status == HTTP_STATUS_DENIED, "got %lu\n", status );

    buf[0] = 0;
    size = sizeof(buf);
    ret = WinHttpQueryHeaders( req, WINHTTP_QUERY_STATUS_TEXT, NULL, buf, &size, NULL );
    ok( ret, "got %lu\n", GetLastError() );
    ok( !lstrcmpW(L"Found", buf), "got %s\n", wine_dbgstr_w(buf) );

    buf[0] = 0;
    size = sizeof(buf);
    ret = WinHttpQueryHeaders( req, WINHTTP_QUERY_RAW_HEADERS_CRLF, NULL, buf, &size, NULL );
    ok( ret, "got %lu\n", GetLastError() );
    if (ret)
    {
        ok( size == lstrlenW(headersW) * sizeof(WCHAR), "got %lu\n", size );
        ok( !lstrcmpW(headersW, buf), "got %s\n", wine_dbgstr_w(buf) );
    }

cleanup:
    WinHttpCloseHandle( req );
    WinHttpCloseHandle( con );
    WinHttpCloseHandle( ses );
}

struct credentials_server
{
    SOCKET s;
    int port;
    LONG count;
    char requests[8][128]; /* "HOST PATH CREDENTIALS TEST" */
    char cookies[8][64];
};

static const char *find_header(const char *buf, const char *name, char *value, int size)
{
    const char *p = strstr(buf, name);
    int i = 0;

    if (p) for (p += strlen(name); *p != '\r' && i < size - 1; p++) value[i++] = *p;
    value[i] = 0;
    return i ? value : "-";
}

struct credentials_connection
{
    struct credentials_server *server;
    SOCKET s;
};

/* A path has steps: "auth" wants credentials, "other" goes to the other name of this computer, "same" to the same one. */
static DWORD CALLBACK credentials_connection_thread(void *arg)
{
    struct credentials_connection *connection = arg;
    struct credentials_server *server = connection->server;
    char buf[2048], host[64], path[64], auth[64], test[64], *p;
    const char *set_cookie = "";
    SOCKET c = connection->s;
    int len, i;

    free(connection);
    server_receive_request(c, buf, sizeof(buf));
    if (!(p = strchr(buf, ' ')))
    {
        closesocket(c);
        return 0;
    }
    len = strcspn(++p, " ");
    lstrcpynA(path, p, min(len + 1, sizeof(path)));
    find_header(buf, "Host: ", host, sizeof(host));
    i = InterlockedIncrement(&server->count) - 1;
    if (i < ARRAY_SIZE(server->requests))
        snprintf(server->requests[i], sizeof(server->requests[0]), "%s %s %s %s", strstr(host, "127.") ? "127" : "localhost",
                 path, find_header(buf, "Authorization: ", auth, sizeof(auth)), find_header(buf, "X-Test: ", test, sizeof(test)));

    if (i < ARRAY_SIZE(server->cookies)) find_header(buf, "\r\nCookie: ", server->cookies[i], sizeof(server->cookies[0]));

    p = path;
    if (!strncmp(p, "/cookie", 7) || !strncmp(p, "/change", 7))
    {
        set_cookie = p[2] == 'h' ? "Set-Cookie: a=7; path=/\r\n" :
                     strstr(host, "127.") ? "Set-Cookie: b=2; path=/\r\n" : "Set-Cookie: a=1; path=/\r\n";
        p += 7;
    }
    if (!strncmp(p, "/auth", 5) && !strstr(buf, "Authorization: "))
        strcpy(buf, "HTTP/1.1 401 Unauthorized\r\nWWW-Authenticate: Basic realm=\"r\"\r\n");
    else
    {
        if (!strncmp(p, "/auth", 5)) p += 5;
        if (!strncmp(p, "/other", 6) || !strncmp(p, "/same", 5))
            sprintf(buf, "HTTP/1.1 302 Found\r\nLocation: http://%s:%u%s\r\n",
                    !strncmp(p, "/same", 5) == !strstr(host, "127.") ? "localhost" : "127.0.0.1", server->port,
                    p + (p[1] == 's' ? 5 : 6));
        else strcpy(buf, "HTTP/1.1 200 OK\r\n");
    }
    strcat(buf, set_cookie);
    strcat(buf, "Content-Length: 0\r\nConnection: close\r\n\r\n");
    send(c, buf, strlen(buf), 0);
    shutdown(c, SD_SEND);
    recv(c, buf, sizeof(buf), 0);
    closesocket(c);
    return 0;
}

static DWORD CALLBACK credentials_server_thread(void *arg)
{
    struct credentials_server *server = arg;
    SOCKET c;

    while ((c = accept(server->s, NULL, NULL)) != INVALID_SOCKET)
    {
        struct credentials_connection *connection = malloc(sizeof(*connection));

        connection->server = server;
        connection->s = c;
        CloseHandle(CreateThread(NULL, 0, credentials_connection_thread, connection, 0, NULL));
    }
    return 0;
}

static void check_url(int line, HINTERNET req, const WCHAR *host, unsigned int port, const WCHAR *path)
{
    WCHAR url[64], expect[64];
    DWORD size = sizeof(url);
    BOOL ret;

    swprintf(expect, ARRAY_SIZE(expect), L"http://%s:%u%s", host, port, path);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_URL, url, &size);
    ok_(__FILE__, line)(ret, "got error %lu\n", GetLastError());
    ok_(__FILE__, line)(!wcscmp(url, expect), "got %s\n", wine_dbgstr_w(url));
}

static DWORD send_and_receive(HINTERNET req)
{
    DWORD status = 0, size = sizeof(status);
    BOOL ret;

    ret = WinHttpSendRequest(req, NULL, 0, NULL, 0, 0, 0);
    ok(ret, "got error %lu\n", GetLastError());
    ret = WinHttpReceiveResponse(req, NULL);
    ok(ret, "got error %lu\n", GetLastError());
    ret = WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER, NULL, &status, &size, NULL);
    ok(ret, "got error %lu\n", GetLastError());
    return status;
}

/* the user of a connection, from an NTLM login with any password */
struct login_connection
{
    SOCKET s;
    unsigned int number;
};
static LONG login_connections, proxy_stopped;

/* The answer is the number of the connection and its user, or "-". The path "/login" wants one. */
static DWORD CALLBACK login_connection_thread(void *arg)
{
    /* any names, and 0123456789abcdef as the challenge */
    static const char challenge[] = "TlRMTVNTUAACAAAABgAGADgAAAAVgoriASNFZ4mrze8AAAAAAAAAAE4ATgA+AAAACgBhSgAAAA9XAEUAWAACAAYAVwBFAFgAAQAM"
        "AFcARQBYAFMAUgBWAAQAEAB3AGUAeAAuAHQAZQBzAHQAAwAYAHMAcgB2AC4AdwBlAHgALgB0AGUAcwB0AAAAAAA=";
    struct login_connection connection = *(struct login_connection *)arg;
    char buf[4096], auth[2048], user[32] = "-", body[64], status[512];
    BYTE token[1536];
    BOOL proxy;
    DWORD size;

    free(arg);
    for (;;)
    {
        server_receive_request(connection.s, buf, sizeof(buf));
        if (!strchr(buf, ' ')) break;
        if (!strncmp(buf, "GET /websocket ", 15))
        {
            find_header(buf, "Sec-WebSocket-Key: ", auth, sizeof(auth));
            create_websocket_accept(auth, status, sizeof(status));
            sprintf(buf, "HTTP/1.1 101 Go on\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: %s\r\n\r\n", status);
            send(connection.s, buf, strlen(buf), 0);
            /* any frame is answered with "hello" */
            if (recv(connection.s, buf, sizeof(buf), 0) > 0) send(connection.s, "\x81\x05hello", 7, 0);
            continue;
        }
        proxy = !strncmp(buf, "GET http://", 11);
        find_header(buf, proxy ? "Proxy-Authorization: NTLM " : "Authorization: NTLM ", auth, sizeof(auth));
        size = sizeof(token);
        if (!CryptStringToBinaryA(auth, 0, CRYPT_STRING_BASE64, token, &size, NULL, NULL) || size < 12) token[8] = 0;
        strcpy(status, "200 OK\r\n");
        if (proxy && token[8] == 1)
        {
            if (!proxy_stopped++) break; /* the first login ends in the middle */
            sprintf(status, "407 Go on\r\nProxy-Authenticate: NTLM %s\r\n", challenge);
        }
        else if (proxy && token[8] != 3) strcpy(status, "407 Who\r\nProxy-Authenticate: NTLM\r\n");
        else if (token[8] == 1)
        {
            strcpy(user, "-");
            sprintf(status, "401 Go on\r\nWWW-Authenticate: NTLM %s\r\n", challenge);
        }
        else if (token[8] == 3 && size > 44)
        {
            DWORD len = *(WORD *)(token + 36), offset = *(DWORD *)(token + 40);

            if (offset <= size && len <= size - offset)
                user[WideCharToMultiByte(CP_ACP, 0, (WCHAR *)(token + offset), len / sizeof(WCHAR), user, sizeof(user) - 1, NULL, NULL)] = 0;
        }
        else if (!strcmp(user, "-") && !strncmp(buf, "GET /login ", 11)) strcpy(status, "401 Who\r\nWWW-Authenticate: NTLM\r\n");
        else if (!strncmp(buf, "GET /slow ", 10)) Sleep(500);
        sprintf(body, "%u %s", connection.number, user);
        sprintf(buf, "HTTP/1.1 %sContent-Length: %u\r\n\r\n%s", status, (int)strlen(body), body);
        send(connection.s, buf, strlen(buf), 0);
    }
    closesocket(connection.s);
    return 0;
}

static DWORD CALLBACK login_server_thread(void *arg)
{
    SOCKET s = *(SOCKET *)arg, c;

    while ((c = accept(s, NULL, NULL)) != INVALID_SOCKET)
    {
        struct login_connection *connection = malloc(sizeof(*connection));

        connection->s = c;
        connection->number = InterlockedIncrement(&login_connections);
        CloseHandle(CreateThread(NULL, 0, login_connection_thread, connection, 0, NULL));
    }
    return 0;
}

static DWORD get_login_answer(HINTERNET ses, int port, const WCHAR *path, const WCHAR *user, BOOL set, char *answer, DWORD answer_size)
{
    DWORD status, size, level = WINHTTP_AUTOLOGON_SECURITY_LEVEL_HIGH; /* not as the user who runs this */
    HINTERNET con, req;
    BOOL ret;

    con = WinHttpConnect(ses, L"localhost", port, 0);
    ok(con != NULL, "got error %lu\n", GetLastError());
    req = WinHttpOpenRequest(con, NULL, path, NULL, NULL, NULL, 0);
    ok(req != NULL, "got error %lu\n", GetLastError());
    ret = WinHttpSetOption(req, WINHTTP_OPTION_AUTOLOGON_POLICY, &level, sizeof(level));
    ok(ret, "got error %lu\n", GetLastError());
    if (user && set)
    {
        ret = WinHttpSetCredentials(req, WINHTTP_AUTH_TARGET_SERVER, WINHTTP_AUTH_SCHEME_NTLM, user, L"any", NULL);
        ok(ret, "got error %lu\n", GetLastError());
    }
    else if (user)
    {
        ret = WinHttpSetOption(req, WINHTTP_OPTION_USERNAME, (void *)user, wcslen(user));
        ok(ret, "got error %lu\n", GetLastError());
        ret = WinHttpSetOption(req, WINHTTP_OPTION_PASSWORD, (void *)L"any", 3);
        ok(ret, "got error %lu\n", GetLastError());
    }
    status = send_and_receive(req);
    size = 0;
    ret = WinHttpReadData(req, answer, answer_size - 1, &size);
    ok(ret, "got error %lu\n", GetLastError());
    answer[size] = 0;
    while (WinHttpReadData(req, &level, sizeof(level), &size) && size) {} /* to the end, so that the connection is kept */
    WinHttpCloseHandle(req);
    WinHttpCloseHandle(con);
    return status;
}

/* who has signed in is the user of the connection, which must not become that of another session */
static void test_connection_login(void)
{
    static const struct
    {
        const char *test;
        BOOL two_sessions;
        const WCHAR *path, *user;
        BOOL same_connection;
        const char *expect;
        BOOL set; /* the credentials with WinHttpSetCredentials(), and not as options */
    }
    tests[] =
    {
        { "nobody", FALSE, L"/", NULL, TRUE, "ann" },
        { "nobody, login", FALSE, L"/login", NULL, TRUE, "ann" },
        { "same", FALSE, L"/login", L"ann", TRUE, "ann" },
        { "another", FALSE, L"/login", L"bob", TRUE, "ann" },
        { "nobody", TRUE, L"/", NULL, FALSE, "-" },
        { "nobody, login", TRUE, L"/login", NULL, FALSE, "-" },
        { "same", TRUE, L"/login", L"ann", FALSE, "ann" },
        { "another", TRUE, L"/login", L"bob", FALSE, "bob" },
        /* these begin the login themselves, and so change the user */
        { "nobody, set", FALSE, L"/login", NULL, TRUE, "ann", TRUE },
        { "same, set", FALSE, L"/login", L"ann", TRUE, "ann", TRUE },
        { "another, set", FALSE, L"/login", L"bob", TRUE, "bob", TRUE },
        { "another, set, no login", FALSE, L"/", L"bob", TRUE, "bob", TRUE },
        { "nobody, set", TRUE, L"/login", NULL, FALSE, "-", TRUE },
        { "another, set", TRUE, L"/login", L"bob", FALSE, "bob", TRUE },
    };
    struct sockaddr_in addr = { AF_INET };
    int size = sizeof(addr), number, number2;
    char answer[64], user[32];
    HINTERNET ses, ses2, con, con2, req;
    WCHAR proxy[32];
    HANDLE thread;
    DWORD status;
    BOOL ret, ntlm = TRUE;
    unsigned int i;
    SOCKET s;

    s = socket(AF_INET, SOCK_STREAM, 0);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ok(!bind(s, (struct sockaddr *)&addr, sizeof(addr)), "got error %d\n", WSAGetLastError());
    ok(!listen(s, 5), "got error %d\n", WSAGetLastError());
    ok(!getsockname(s, (struct sockaddr *)&addr, &size), "got error %d\n", WSAGetLastError());
    thread = CreateThread(NULL, 0, login_server_thread, &s, 0, NULL);

    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        winetest_push_context("%s sessions, %s", tests[i].two_sessions ? "two" : "one", tests[i].test);
        ses = WinHttpOpen(L"winetest", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0);
        ok(ses != NULL, "got error %lu\n", GetLastError());
        ses2 = tests[i].two_sessions ? WinHttpOpen(L"winetest", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0) : ses;

        status = get_login_answer(ses, ntohs(addr.sin_port), L"/login", L"ann", tests[i].set, answer, sizeof(answer));
        if (!i && status == 401 && strcmp(winetest_platform, "windows"))
        {
            skip("no NTLM\n");
            ntlm = FALSE;
            if (ses2 != ses) WinHttpCloseHandle(ses2);
            WinHttpCloseHandle(ses);
            winetest_pop_context();
            break;
        }
        ok(status == 200, "got status %lu\n", status);
        ok(sscanf(answer, "%d %31s", &number, user) == 2 && !strcmp(user, "ann"), "got %s\n", answer);

        status = get_login_answer(ses2, ntohs(addr.sin_port), tests[i].path, tests[i].user, tests[i].set, answer,
                                  sizeof(answer));
        ok(status == (wcscmp(tests[i].path, L"/login") || strcmp(tests[i].expect, "-") ? 200 : 401), "got status %lu\n", status);
        ok(sscanf(answer, "%d %31s", &number2, user) == 2 && !strcmp(user, tests[i].expect), "got %s\n", answer);
        ok((number == number2) == tests[i].same_connection || broken(number != number2) /* rarely */,
           "got connection %d after %d\n", number2, number);

        if (ses2 != ses) WinHttpCloseHandle(ses2);
        WinHttpCloseHandle(ses);
        winetest_pop_context();
    }

    /* the answer that nobody has waited for is not that to another request */
    ses = WinHttpOpen(L"winetest", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0);
    ok(ses != NULL, "got error %lu\n", GetLastError());
    /* a name of its own, or the first request could get a connection that is left from above */
    con2 = WinHttpConnect(ses, L"127.0.0.1", ntohs(addr.sin_port), 0);
    ok(con2 != NULL, "got error %lu\n", GetLastError());
    req = WinHttpOpenRequest(con2, NULL, L"/slow", NULL, NULL, NULL, 0);
    ok(req != NULL, "got error %lu\n", GetLastError());
    number = login_connections + 1;
    for (i = 0; i < 2; i++)
    {
        size = i ? 10000 : 100;
        ret = WinHttpSetOption(req, WINHTTP_OPTION_RECEIVE_RESPONSE_TIMEOUT, &size, sizeof(size));
        ok(ret, "got error %lu\n", GetLastError());
        ret = WinHttpSendRequest(req, NULL, 0, NULL, 0, 0, 0);
        ok(ret, "got error %lu\n", GetLastError());
        ret = WinHttpReceiveResponse(req, NULL);
        ok(ret || !i, "got error %lu\n", GetLastError());
        if (!ret) number++; /* Windows waits longer */
    }
    ok(login_connections == number || broken(login_connections > number) /* rarely */, "got connection %ld, expected %d\n", login_connections, number);
    WinHttpCloseHandle(req);
    WinHttpCloseHandle(con2);

    if (!ntlm) goto websocket;

    /* a login at a proxy that ends in the middle begins again when the request is sent again */
    swprintf(proxy, ARRAY_SIZE(proxy), L"127.0.0.1:%u", ntohs(addr.sin_port));
    ses2 = WinHttpOpen(L"winetest", WINHTTP_ACCESS_TYPE_NAMED_PROXY, proxy, NULL, 0);
    ok(ses2 != NULL, "got error %lu\n", GetLastError());
    con2 = WinHttpConnect(ses2, L"winetest.test", 80, 0);
    ok(con2 != NULL, "got error %lu\n", GetLastError());
    req = WinHttpOpenRequest(con2, NULL, L"/", NULL, NULL, NULL, 0);
    ok(req != NULL, "got error %lu\n", GetLastError());
    ret = WinHttpSetCredentials(req, WINHTTP_AUTH_TARGET_PROXY, WINHTTP_AUTH_SCHEME_NTLM, L"ann", L"any", NULL);
    ok(ret, "got error %lu\n", GetLastError());
    ret = WinHttpSendRequest(req, NULL, 0, NULL, 0, 0, 0) && WinHttpReceiveResponse(req, NULL);
    ok(!ret, "unexpected success\n");
    ok(GetLastError() == ERROR_WINHTTP_INVALID_SERVER_RESPONSE, "got error %lu\n", GetLastError());
    status = send_and_receive(req);
    ok(status == 200, "got status %lu\n", status);
    ok(proxy_stopped == 2, "got %ld\n", proxy_stopped);
    WinHttpCloseHandle(req);
    WinHttpCloseHandle(con2);
    WinHttpCloseHandle(ses2);

websocket:
    /* the connection of a websocket is nobody else's */
    con = WinHttpConnect(ses, L"localhost", ntohs(addr.sin_port), 0);
    ok(con != NULL, "got error %lu\n", GetLastError());
    for (i = 0; pWinHttpWebSocketCompleteUpgrade && i < 2; i++)
    {
        WINHTTP_WEB_SOCKET_BUFFER_TYPE type;
        HINTERNET socket;
        DWORD len;

        winetest_push_context("%s", i ? "sent again" : "read");
        req = WinHttpOpenRequest(con, NULL, L"/websocket", NULL, NULL, NULL, 0);
        ok(req != NULL, "got error %lu\n", GetLastError());
        ret = WinHttpSetOption(req, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, NULL, 0);
        ok(ret, "got error %lu\n", GetLastError());
        status = send_and_receive(req);
        ok(status == 101, "got status %lu\n", status);
        number = login_connections;
        socket = pWinHttpWebSocketCompleteUpgrade(req, 0);
        ok(socket != NULL, "got error %lu\n", GetLastError());
        if (!i)
        {
            len = 0xdeadbeef;
            ret = WinHttpReadData(req, answer, sizeof(answer), &len);
            todo_wine ok(!ret && GetLastError() == ERROR_WINHTTP_OPERATION_CANCELLED, "got %d, error %lu\n", ret, GetLastError());
        }
        else
        {
            ret = WinHttpSendRequest(req, NULL, 0, NULL, 0, 0, 0);
            ok(ret, "got error %lu\n", GetLastError());
            ok(login_connections > number, "got the connection of the websocket\n");
        }
        status = get_login_answer(ses, ntohs(addr.sin_port), L"/", NULL, FALSE, answer, sizeof(answer));
        ok(status == 200, "got status %lu\n", status);
        ok(atoi(answer) != number, "got the connection of the websocket\n");
        status = pWinHttpWebSocketSend(socket, WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE, (void *)"hi", 2);
        ok(!status, "got error %lu\n", status);
        len = 0;
        status = pWinHttpWebSocketReceive(socket, answer, sizeof(answer), &len, &type);
        ok(!status, "got error %lu\n", status);
        ok(len == 5 && !memcmp(answer, "hello", 5), "got %lu bytes\n", len);
        WinHttpCloseHandle(socket);
        WinHttpCloseHandle(req);
        winetest_pop_context();
    }
    WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);

    closesocket(s);
    WaitForSingleObject(thread, INFINITE);
    CloseHandle(thread);
}

/* the stored cookies are those of the current address */
static void test_cookies_redirect(void)
{
    static const struct
    {
        const WCHAR *first[2]; /* requests that get cookies, one from each server */
        const WCHAR *path;
        const WCHAR *header;
        BOOL disable, again;
        const char *cookies[4];
    }
    tests[] =
    {
        { { L"/cookie" }, L"/other/ok", NULL, FALSE, FALSE, { "a=1", "" } },
        { { L"/cookie", L"/cookie" }, L"/other/ok", NULL, FALSE, FALSE, { "a=1", "b=2" } },
        { { NULL, L"/cookie" }, L"/other/ok", NULL, FALSE, FALSE, { "", "b=2" } },
        { { L"/cookie", L"/cookie" }, L"/other/other/ok", NULL, FALSE, FALSE, { "a=1", "b=2", "a=1" } },
        { { L"/cookie" }, L"/same/ok", NULL, FALSE, FALSE, { "a=1", "a=1" } },
        { { L"/cookie" }, L"/change/same/ok", NULL, FALSE, FALSE, { "a=1", "a=7" } },
        { { L"/cookie" }, L"/auth", NULL, FALSE, FALSE, { "a=1", "a=1" } },
        { { L"/cookie" }, L"/change/auth/other/ok", NULL, FALSE, FALSE, { "a=1", "a=7", "" } },
        { { L"/cookie" }, L"/ok", NULL, FALSE, TRUE, { "a=1", "a=1" } },
        /* the program's own one goes everywhere, and is the only one that it sees */
        { { NULL }, L"/other/ok", L"Cookie: p=9", FALSE, FALSE, { "p=9", "p=9" } },
        { { L"/cookie", L"/cookie" }, L"/other/ok", L"Cookie: p=9", FALSE, FALSE, { "p=9; a=1", "p=9; b=2" } },
        { { L"/cookie" }, L"/same/ok", L"Cookie: p=9", FALSE, FALSE, { "p=9; a=1", "p=9; a=1" } },
        { { L"/cookie" }, L"/auth", L"Cookie: p=9", FALSE, FALSE, { "p=9; a=1", "p=9; a=1" } },
        { { L"/cookie" }, L"/ok", L"Cookie: p=9", FALSE, TRUE, { "p=9; a=1", "p=9; a=1" } },
        { { L"/cookie", L"/cookie" }, L"/other/ok", L"Cookie: p=9", TRUE, FALSE, { "p=9", "p=9" } },
    };
    static const WCHAR *const hosts[] = { L"localhost", L"127.0.0.1" };
    struct sockaddr_in addr = { AF_INET };
    struct credentials_server server;
    int len = sizeof(addr), count;
    DWORD size, disable, err;
    HINTERNET ses, con, req;
    unsigned int i, j;
    WCHAR buf[64];
    HANDLE thread;
    WSADATA data;
    BOOL ret;

    WSAStartup(MAKEWORD(2, 2), &data);
    memset(&server, 0, sizeof(server));
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    server.s = socket(AF_INET, SOCK_STREAM, 0);
    ok(!bind(server.s, (struct sockaddr *)&addr, sizeof(addr)), "got error %d\n", WSAGetLastError());
    ok(!listen(server.s, 8), "got error %d\n", WSAGetLastError());
    getsockname(server.s, (struct sockaddr *)&addr, &len);
    server.port = ntohs(addr.sin_port);
    thread = CreateThread(NULL, 0, credentials_server_thread, &server, 0, NULL);

    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        winetest_push_context("%u", i);
        ses = WinHttpOpen(L"winetest", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0);
        ok(ses != NULL, "got error %lu\n", GetLastError());
        for (j = 0; j < ARRAY_SIZE(tests[i].first); j++)
        {
            if (!tests[i].first[j]) continue;
            con = WinHttpConnect(ses, hosts[j], server.port, 0);
            req = WinHttpOpenRequest(con, NULL, tests[i].first[j], NULL, NULL, NULL, 0);
            ret = WinHttpSendRequest(req, NULL, 0, NULL, 0, 0, 0) && WinHttpReceiveResponse(req, NULL);
            ok(ret, "got error %lu\n", GetLastError());
            WinHttpCloseHandle(req);
            WinHttpCloseHandle(con);
        }
        server.count = 0;
        memset(server.cookies, 0, sizeof(server.cookies));

        con = WinHttpConnect(ses, L"localhost", server.port, 0);
        ok(con != NULL, "got error %lu\n", GetLastError());
        req = WinHttpOpenRequest(con, NULL, tests[i].path, NULL, NULL, NULL, 0);
        ok(req != NULL, "got error %lu\n", GetLastError());
        if (tests[i].disable)
        {
            disable = WINHTTP_DISABLE_COOKIES;
            ret = WinHttpSetOption(req, WINHTTP_OPTION_DISABLE_FEATURE, &disable, sizeof(disable));
            ok(ret, "got error %lu\n", GetLastError());
        }
        ret = WinHttpSetOption(req, WINHTTP_OPTION_USERNAME, (void *)L"user", 4);
        ok(ret, "got error %lu\n", GetLastError());
        ret = WinHttpSetOption(req, WINHTTP_OPTION_PASSWORD, (void *)L"opt", 3);
        ok(ret, "got error %lu\n", GetLastError());
        for (j = 0; j <= tests[i].again; j++)
        {
            ret = WinHttpSendRequest(req, j ? NULL : tests[i].header, j || !tests[i].header ? 0 : -1, NULL, 0, 0, 0);
            ok(ret, "got error %lu\n", GetLastError());
            ret = WinHttpReceiveResponse(req, NULL);
            ok(ret, "got error %lu\n", GetLastError());
        }
        for (count = 0; count < ARRAY_SIZE(tests[i].cookies) && tests[i].cookies[count]; count++)
            ok(!strcmp(server.cookies[count], tests[i].cookies[count]), "request %d: got %s\n", count, server.cookies[count]);
        ok(server.count == count, "got %ld requests\n", server.count);

        size = sizeof(buf);
        ret = WinHttpQueryHeaders(req, WINHTTP_QUERY_COOKIE | WINHTTP_QUERY_FLAG_REQUEST_HEADERS, NULL, buf, &size, NULL);
        err = GetLastError();
        if (tests[i].header) ok(ret && !wcscmp(buf, tests[i].header + 8), "got %d, %s\n", ret, wine_dbgstr_w(buf));
        else ok(!ret && err == ERROR_WINHTTP_HEADER_NOT_FOUND, "got %d, error %lu\n", ret, err);
        WinHttpCloseHandle(req);
        WinHttpCloseHandle(con);
        WinHttpCloseHandle(ses);
        winetest_pop_context();
    }

    closesocket(server.s);
    WaitForSingleObject(thread, INFINITE);
    CloseHandle(thread);
    WSACleanup();
}

/* credentials are for one request to one address, and headers of the program go everywhere */
static void test_credentials_redirect(void)
{
#define SET "Basic dXNlcjpzZXQ="
#define OPT "Basic dXNlcjpvcHQ="
#define OWN "Basic b3duOm93bg=="
    static const struct
    {
        const WCHAR *path;
        char what;          /* 's'et as credentials, as 'o'ptions, or as the program's 'h'eader, 'b'oth 's' and 'h' */
        DWORD status[2];    /* of the request, and of the same once more */
        const char *requests[7];
    }
    tests[] =
    {
        { L"/ok", 's', { 200, 200 }, { "localhost /ok "SET" 1", "localhost /ok - 1" }},
        { L"/auth/ok", 's', { 200, 401 }, { "localhost /auth/ok "SET" 1", "localhost /auth/ok - 1" }},
        { L"/same/ok", 's', { 200, 200 }, { "localhost /same/ok "SET" 1", "localhost /ok - 1", "localhost /ok - 1" }},
        { L"/other/ok", 's', { 200, 200 }, { "localhost /other/ok "SET" 1", "127 /ok - 1", "127 /ok - 1" }},
        { L"/other/auth/ok", 's', { 401, 401 }, { "localhost /other/auth/ok "SET" 1", "127 /auth/ok - 1", "127 /auth/ok - 1" }},
        { L"/other/other/ok", 's', { 200, 200 }, { "localhost /other/other/ok "SET" 1", "127 /other/ok - 1", "localhost /ok - 1", "localhost /ok - 1" }},
        { L"/ok", 'o', { 200, 200 }, { "localhost /ok - 1", "localhost /ok - 1" }},
        { L"/auth/ok", 'o', { 200, 401 }, { "localhost /auth/ok - 1", "localhost /auth/ok "OPT" 1", "localhost /auth/ok - 1" }},
        { L"/auth/other/ok", 'o', { 200, 200 }, { "localhost /auth/other/ok - 1", "localhost /auth/other/ok "OPT" 1", "127 /ok - 1", "127 /ok - 1" }},
        { L"/other/auth/ok", 'o', { 401, 401 }, { "localhost /other/auth/ok - 1", "127 /auth/ok - 1", "127 /auth/ok - 1" }},
        { L"/same/auth/ok", 'o', { 401, 401 }, { "localhost /same/auth/ok - 1", "localhost /auth/ok - 1", "localhost /auth/ok - 1" }},
        { L"/other/auth/ok", 'h', { 200, 200 }, { "localhost /other/auth/ok "OWN" 1", "127 /auth/ok "OWN" 1", "127 /auth/ok "OWN" 1" }},
        { L"/other/ok", 'b', { 200, 200 }, { "localhost /other/ok "SET" 1", "127 /ok "OWN" 1", "127 /ok "OWN" 1" }},
    };
    /* the program's own header after a request with credentials, whose header it can't see */
    static const struct
    {
        DWORD flags, error;
        const char *request;
    }
    own_tests[] =
    {
        { WINHTTP_ADDREQ_FLAG_ADD_IF_NEW, 0, "localhost /own own -" },
        { WINHTTP_ADDREQ_FLAG_ADD, 0, "localhost /own own -" },
        { WINHTTP_ADDREQ_FLAG_COALESCE_WITH_COMMA, 0, "localhost /own own -" },
        { WINHTTP_ADDREQ_FLAG_REPLACE | WINHTTP_ADDREQ_FLAG_ADD, 0, "localhost /own own -" },
        { WINHTTP_ADDREQ_FLAG_REPLACE, ERROR_WINHTTP_HEADER_NOT_FOUND, "localhost /own - -" },
    };
    struct credentials_server server;
    HINTERNET ses, con, req, req2, parent;
    struct sockaddr_in addr;
    unsigned int i, j;
    HANDLE thread;
    WCHAR buf[64];
    DWORD size, status;
    WSADATA data;
    int len;
    BOOL ret;

    WSAStartup(MAKEWORD(2, 2), &data);
    memset(&server, 0, sizeof(server));
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    server.s = socket(AF_INET, SOCK_STREAM, 0);
    ok(!bind(server.s, (struct sockaddr *)&addr, sizeof(addr)), "got error %d\n", WSAGetLastError());
    ok(!listen(server.s, 8), "got error %d\n", WSAGetLastError());
    len = sizeof(addr);
    getsockname(server.s, (struct sockaddr *)&addr, &len);
    server.port = ntohs(addr.sin_port);
    thread = CreateThread(NULL, 0, credentials_server_thread, &server, 0, NULL);

    ses = WinHttpOpen(L"winetest", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0);
    ok(ses != NULL, "got error %lu\n", GetLastError());
    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        winetest_push_context("%u", i);
        server.count = 0;
        memset(server.requests, 0, sizeof(server.requests));
        con = WinHttpConnect(ses, L"localhost", server.port, 0);
        ok(con != NULL, "got error %lu\n", GetLastError());
        req = WinHttpOpenRequest(con, NULL, tests[i].path, NULL, NULL, NULL, 0);
        ok(req != NULL, "got error %lu\n", GetLastError());
        ret = WinHttpAddRequestHeaders(req, L"X-Test: 1", ~0u, WINHTTP_ADDREQ_FLAG_ADD);
        ok(ret, "got error %lu\n", GetLastError());
        if (tests[i].what == 'h' || tests[i].what == 'b')
        {
            ret = WinHttpAddRequestHeaders(req, L"Authorization: Basic b3duOm93bg==", ~0u, WINHTTP_ADDREQ_FLAG_ADD);
            ok(ret, "got error %lu\n", GetLastError());
        }
        if (tests[i].what == 's' || tests[i].what == 'b')
        {
            ret = WinHttpSetCredentials(req, WINHTTP_AUTH_TARGET_SERVER, WINHTTP_AUTH_SCHEME_BASIC, L"user", L"set", NULL);
            ok(ret, "got error %lu\n", GetLastError());
        }
        if (tests[i].what == 'o')
        {
            ret = WinHttpSetOption(req, WINHTTP_OPTION_USERNAME, (void *)L"user", 4);
            ok(ret, "got error %lu\n", GetLastError());
            ret = WinHttpSetOption(req, WINHTTP_OPTION_PASSWORD, (void *)L"opt", 3);
            ok(ret, "got error %lu\n", GetLastError());
        }
        for (j = 0; j < 2; j++)
        {
            status = send_and_receive(req);
            ok(status == tests[i].status[j], "%u: got %lu\n", j, status);
            size = sizeof(buf);
            ret = WinHttpQueryOption(req, WINHTTP_OPTION_USERNAME, buf, &size);
            ok(ret, "got error %lu\n", GetLastError());
            ok(!buf[0], "got %s\n", wine_dbgstr_w(buf));
        }
        for (j = 0; j < ARRAY_SIZE(server.requests) && (server.requests[j][0] || tests[i].requests[j]); j++)
            ok(tests[i].requests[j] && !strcmp(server.requests[j], tests[i].requests[j]), "%u: got %s\n", j, server.requests[j]);

        size = sizeof(parent);
        ret = WinHttpQueryOption(req, WINHTTP_OPTION_PARENT_HANDLE, &parent, &size);
        ok(ret && parent == con, "got %p, error %lu\n", parent, GetLastError());
        WinHttpCloseHandle(req);

        /* another request of this connection goes where the program connected to */
        server.count = 0;
        memset(server.requests, 0, sizeof(server.requests));
        req = WinHttpOpenRequest(con, NULL, L"/next", NULL, NULL, NULL, 0);
        ok(req != NULL, "got error %lu\n", GetLastError());
        ret = WinHttpSetCredentials(req, WINHTTP_AUTH_TARGET_SERVER, WINHTTP_AUTH_SCHEME_BASIC, L"user", L"set", NULL);
        ok(ret, "got error %lu\n", GetLastError());
        WinHttpCloseHandle(con);
        status = send_and_receive(req);
        ok(status == 200, "got %lu\n", status);
        ok(!strcmp(server.requests[0], "localhost /next "SET" -"), "got %s\n", server.requests[0]);
        WinHttpCloseHandle(req);
        winetest_pop_context();
    }

    for (i = 0; i < ARRAY_SIZE(own_tests); i++)
    {
        winetest_push_context("own %u", i);
        server.count = 0;
        memset(server.requests, 0, sizeof(server.requests));
        con = WinHttpConnect(ses, L"localhost", server.port, 0);
        ok(con != NULL, "got error %lu\n", GetLastError());
        req = WinHttpOpenRequest(con, NULL, L"/own", NULL, NULL, NULL, 0);
        ok(req != NULL, "got error %lu\n", GetLastError());
        ret = WinHttpSetCredentials(req, WINHTTP_AUTH_TARGET_SERVER, WINHTTP_AUTH_SCHEME_BASIC, L"user", L"set", NULL);
        ok(ret, "got error %lu\n", GetLastError());
        status = send_and_receive(req);
        ok(status == 200, "got %lu\n", status);
        SetLastError(0xdeadbeef);
        ret = WinHttpAddRequestHeaders(req, L"Authorization: own", ~0u, own_tests[i].flags);
        ok(ret == !own_tests[i].error, "got %d\n", ret);
        if (!ret) ok(GetLastError() == own_tests[i].error, "got error %lu\n", GetLastError());
        status = send_and_receive(req);
        ok(status == 200, "got %lu\n", status);
        ok(!strcmp(server.requests[0], "localhost /own "SET" -"), "got %s\n", server.requests[0]);
        ok(!strcmp(server.requests[1], own_tests[i].request), "got %s\n", server.requests[1]);
        WinHttpCloseHandle(req);
        WinHttpCloseHandle(con);
        winetest_pop_context();
    }

    /* two requests of one connection at the same time, and one is redirected */
    server.count = 0;
    memset(server.requests, 0, sizeof(server.requests));
    con = WinHttpConnect(ses, L"localhost", server.port, 0);
    ok(con != NULL, "got error %lu\n", GetLastError());
    req = WinHttpOpenRequest(con, NULL, L"/other/ok", NULL, NULL, NULL, 0);
    ok(req != NULL, "got error %lu\n", GetLastError());
    req2 = WinHttpOpenRequest(con, NULL, L"/next", NULL, NULL, NULL, 0);
    ok(req2 != NULL, "got error %lu\n", GetLastError());
    ret = WinHttpSendRequest(req, NULL, 0, NULL, 0, 0, 0);
    ok(ret, "got error %lu\n", GetLastError());
    ret = WinHttpSendRequest(req2, NULL, 0, NULL, 0, 0, 0);
    ok(ret, "got error %lu\n", GetLastError());
    ret = WinHttpReceiveResponse(req, NULL);
    ok(ret, "got error %lu\n", GetLastError());
    check_url(__LINE__, req, L"127.0.0.1", server.port, L"/ok");
    check_url(__LINE__, req2, L"localhost", server.port, L"/next");
    ret = WinHttpReceiveResponse(req2, NULL);
    ok(ret, "got error %lu\n", GetLastError());
    ret = WinHttpSetCredentials(req2, WINHTTP_AUTH_TARGET_SERVER, WINHTTP_AUTH_SCHEME_BASIC, L"user", L"set", NULL);
    ok(ret, "got error %lu\n", GetLastError());
    status = send_and_receive(req2);
    ok(status == 200, "got %lu\n", status);
    ok(server.count == 4, "got %ld requests\n", server.count);
    ok(!strcmp(server.requests[3], "localhost /next "SET" -"), "got %s\n", server.requests[3]);
    WinHttpCloseHandle(req2);
    WinHttpCloseHandle(req);
    WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);

    closesocket(server.s);
    WaitForSingleObject(thread, 10000);
    CloseHandle(thread);
    WSACleanup();
#undef SET
#undef OPT
#undef OWN
}

static void test_credentials(void)
{
    static WCHAR userW[] = {'u','s','e','r',0};
    static WCHAR passW[] = {'p','a','s','s',0};
    static WCHAR proxy_userW[] = {'p','r','o','x','y','u','s','e','r',0};
    static WCHAR proxy_passW[] = {'p','r','o','x','y','p','a','s','s',0};
    HINTERNET ses, con, req;
    DWORD size, error;
    WCHAR buffer[32];
    BOOL ret;

    ses = WinHttpOpen(L"winetest", 0, proxy_userW, proxy_passW, 0);
    ok(ses != NULL, "failed to open session %lu\n", GetLastError());

    con = WinHttpConnect(ses, L"localhost", 0, 0);
    ok(con != NULL, "failed to open a connection %lu\n", GetLastError());

    req = WinHttpOpenRequest(con, NULL, NULL, NULL, NULL, NULL, 0);
    ok(req != NULL, "failed to open a request %lu\n", GetLastError());

    size = ARRAY_SIZE(buffer);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_PROXY_USERNAME, &buffer, &size);
    ok(ret, "failed to query proxy username %lu\n", GetLastError());
    ok(!buffer[0], "unexpected result %s\n", wine_dbgstr_w(buffer));
    ok(!size, "expected 0, got %lu\n", size);

    size = 4;
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_PROXY_USERNAME, NULL, &size);
    ok(!ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER, "Unexpected error %lu\n", GetLastError());
    ok(size == 2, "Unexpected size %lu\n", size);

    size = ARRAY_SIZE(buffer);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_PROXY_PASSWORD, &buffer, &size);
    ok(ret, "failed to query proxy password %lu\n", GetLastError());
    ok(!buffer[0], "unexpected result %s\n", wine_dbgstr_w(buffer));
    ok(!size, "expected 0, got %lu\n", size);

    size = 4;
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_PROXY_PASSWORD, NULL, &size);
    ok(!ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER, "Unexpected error %lu\n", GetLastError());
    ok(size == 2, "Unexpected size %lu\n", size);

    ret = WinHttpSetOption(req, WINHTTP_OPTION_PROXY_USERNAME, proxy_userW, lstrlenW(proxy_userW));
    ok(ret, "failed to set username %lu\n", GetLastError());

    size = ARRAY_SIZE(buffer);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_PROXY_USERNAME, &buffer, &size);
    ok(ret, "failed to query proxy username %lu\n", GetLastError());
    ok(!wcscmp(buffer, proxy_userW), "unexpected result %s\n", wine_dbgstr_w(buffer));
    ok(size == lstrlenW(proxy_userW) * sizeof(WCHAR), "unexpected result %lu\n", size);

    /* Exact buffer size match. */
    size = (lstrlenW(proxy_userW) + 1) * sizeof(WCHAR);
    buffer[0] = 0;
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_PROXY_USERNAME, &buffer, &size);
    ok(ret, "failed to query proxy username %lu\n", GetLastError());
    ok(!wcscmp(buffer, proxy_userW), "unexpected result %s\n", wine_dbgstr_w(buffer));
    ok(size == lstrlenW(proxy_userW) * sizeof(WCHAR), "unexpected result %lu\n", size);

    buffer[0] = 0x1;
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_PROXY_USERNAME, &buffer, &size);
    ok(!ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER, "Unexpected error %lu\n", GetLastError());
    ok(*buffer == 0x1, "unexpected result %s\n", wine_dbgstr_w(buffer));
    ok(size == (lstrlenW(proxy_userW) + 1) * sizeof(WCHAR), "unexpected result %lu\n", size);

    size = 0;
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_PROXY_USERNAME, NULL, &size);
    ok(!ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER, "Unexpected error %lu\n", GetLastError());
    ok(size == (lstrlenW(proxy_userW) + 1) * sizeof(WCHAR), "Unexpected size %lu\n", size);

    size = ARRAY_SIZE(buffer);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_USERNAME, &buffer, &size);
    ok(ret, "failed to query username %lu\n", GetLastError());
    ok(!buffer[0], "unexpected result %s\n", wine_dbgstr_w(buffer));
    ok(!size, "expected 0, got %lu\n", size);

    size = 4;
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_USERNAME, NULL, &size);
    ok(!ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER, "Unexpected error %lu\n", GetLastError());
    ok(size == 2, "Unexpected size %lu\n", size);

    size = ARRAY_SIZE(buffer);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_PASSWORD, &buffer, &size);
    ok(ret, "failed to query password %lu\n", GetLastError());
    ok(!buffer[0], "unexpected result %s\n", wine_dbgstr_w(buffer));
    ok(!size, "expected 0, got %lu\n", size);

    size = 4;
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_PASSWORD, NULL, &size);
    ok(!ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER, "Unexpected error %lu\n", GetLastError());
    ok(size == 2, "Unexpected size %lu\n", size);

    ret = WinHttpSetOption(req, WINHTTP_OPTION_PROXY_PASSWORD, proxy_passW, lstrlenW(proxy_passW));
    ok(ret, "failed to set proxy password %lu\n", GetLastError());

    size = ARRAY_SIZE(buffer);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_PROXY_PASSWORD, &buffer, &size);
    ok(ret, "failed to query proxy password %lu\n", GetLastError());
    ok(!wcscmp(buffer, proxy_passW), "unexpected result %s\n", wine_dbgstr_w(buffer));
    ok(size == lstrlenW(proxy_passW) * sizeof(WCHAR), "unexpected result %lu\n", size);

    /* Exact buffer size match. */
    size = (lstrlenW(proxy_passW) + 1) * sizeof(WCHAR);
    buffer[0] = 0;
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_PROXY_PASSWORD, &buffer, &size);
    ok(ret, "failed to query proxy password %lu\n", GetLastError());
    ok(!wcscmp(buffer, proxy_passW), "unexpected result %s\n", wine_dbgstr_w(buffer));
    ok(size == lstrlenW(proxy_passW) * sizeof(WCHAR), "unexpected result %lu\n", size);

    buffer[0] = 0x1;
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_PROXY_PASSWORD, &buffer, &size);
    ok(!ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER, "Unexpected error %lu\n", GetLastError());
    ok(*buffer == 0x1, "unexpected result %s\n", wine_dbgstr_w(buffer));
    ok(size == (lstrlenW(proxy_passW) + 1) * sizeof(WCHAR), "unexpected result %lu\n", size);

    size = 0;
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_PROXY_PASSWORD, NULL, &size);
    ok(!ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER, "Unexpected error %lu\n", GetLastError());
    ok(size == (lstrlenW(proxy_passW) + 1) * sizeof(WCHAR), "Unexpected size %lu\n", size);

    ret = WinHttpSetOption(req, WINHTTP_OPTION_USERNAME, userW, lstrlenW(userW));
    ok(ret, "failed to set username %lu\n", GetLastError());

    size = ARRAY_SIZE(buffer);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_USERNAME, &buffer, &size);
    ok(ret, "failed to query username %lu\n", GetLastError());
    ok(!wcscmp(buffer, userW), "unexpected result %s\n", wine_dbgstr_w(buffer));
    ok(size == lstrlenW(userW) * sizeof(WCHAR), "unexpected result %lu\n", size);

    /* Exact buffer size match. */
    size = (lstrlenW(userW) + 1) * sizeof(WCHAR);
    buffer[0] = 0;
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_USERNAME, &buffer, &size);
    ok(ret, "failed to query username %lu\n", GetLastError());
    ok(!wcscmp(buffer, userW), "unexpected result %s\n", wine_dbgstr_w(buffer));
    ok(size == lstrlenW(userW) * sizeof(WCHAR), "unexpected result %lu\n", size);

    buffer[0] = 0x1;
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_USERNAME, &buffer, &size);
    ok(!ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER, "Unexpected error %lu\n", GetLastError());
    ok(*buffer == 0x1, "unexpected result %s\n", wine_dbgstr_w(buffer));
    ok(size == (lstrlenW(userW) + 1) * sizeof(WCHAR), "unexpected result %lu\n", size);

    size = 0;
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_USERNAME, NULL, &size);
    ok(!ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER, "Unexpected error %lu\n", GetLastError());
    ok(size == (lstrlenW(userW) + 1) * sizeof(WCHAR), "Unexpected size %lu\n", size);

    ret = WinHttpSetOption(req, WINHTTP_OPTION_PASSWORD, passW, lstrlenW(passW));
    ok(ret, "failed to set password %lu\n", GetLastError());

    size = ARRAY_SIZE(buffer);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_PASSWORD, &buffer, &size);
    ok(ret, "failed to query password %lu\n", GetLastError());
    ok(!wcscmp(buffer, passW), "unexpected result %s\n", wine_dbgstr_w(buffer));
    ok(size == lstrlenW(passW) * sizeof(WCHAR), "unexpected result %lu\n", size);

    /* Exact buffer size match. */
    buffer[0] = 0;
    size = (lstrlenW(passW) + 1) * sizeof(WCHAR);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_PASSWORD, &buffer, &size);
    ok(ret, "failed to query password %lu\n", GetLastError());
    ok(!wcscmp(buffer, passW), "unexpected result %s\n", wine_dbgstr_w(buffer));
    ok(size == lstrlenW(passW) * sizeof(WCHAR), "unexpected result %lu\n", size);

    buffer[0] = 0x1;
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_PASSWORD, &buffer, &size);
    ok(!ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER, "Unexpected error %lu\n", GetLastError());
    ok(*buffer == 0x1, "unexpected result %s\n", wine_dbgstr_w(buffer));
    ok(size == (lstrlenW(passW) + 1) * sizeof(WCHAR), "unexpected result %lu\n", size);

    size = 0;
    SetLastError(0xdeadbeef);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_PASSWORD, NULL, &size);
    ok(!ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER, "Unexpected error %lu\n", GetLastError());
    ok(size == (lstrlenW(passW) + 1) * sizeof(WCHAR), "Unexpected size %lu\n", size);

    WinHttpCloseHandle(req);

    req = WinHttpOpenRequest(con, NULL, NULL, NULL, NULL, NULL, 0);
    ok(req != NULL, "failed to open a request %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    ret = WinHttpSetCredentials(req, WINHTTP_AUTH_TARGET_SERVER, WINHTTP_AUTH_SCHEME_BASIC, userW, NULL, NULL);
    error = GetLastError();
    ok(!ret, "expected failure\n");
    ok(error == ERROR_INVALID_PARAMETER, "expected ERROR_INVALID_PARAMETER, got %lu\n", error);

    SetLastError(0xdeadbeef);
    ret = WinHttpSetCredentials(req, WINHTTP_AUTH_TARGET_SERVER, WINHTTP_AUTH_SCHEME_BASIC, NULL, passW, NULL);
    error = GetLastError();
    ok(!ret, "expected failure\n");
    ok(error == ERROR_INVALID_PARAMETER, "expected ERROR_INVALID_PARAMETER, got %lu\n", error);

    ret = WinHttpSetCredentials(req, WINHTTP_AUTH_TARGET_SERVER, WINHTTP_AUTH_SCHEME_BASIC, userW, passW, NULL);
    ok(ret, "failed to set credentials %lu\n", GetLastError());

    size = ARRAY_SIZE(buffer);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_USERNAME, &buffer, &size);
    ok(ret, "failed to query username %lu\n", GetLastError());
    ok(!buffer[0], "unexpected result %s\n", wine_dbgstr_w(buffer));
    ok(!size, "expected 0, got %lu\n", size);

    size = ARRAY_SIZE(buffer);
    ret = WinHttpQueryOption(req, WINHTTP_OPTION_PASSWORD, &buffer, &size);
    ok(ret, "failed to query password %lu\n", GetLastError());
    ok(!buffer[0], "unexpected result %s\n", wine_dbgstr_w(buffer));
    ok(!size, "expected 0, got %lu\n", size);

    WinHttpCloseHandle(req);
    WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
}

static void test_IWinHttpRequest(int port)
{
    static const WCHAR data_start[] = {'<','!','D','O','C','T','Y','P','E',' ','h','t','m','l',' ','P','U','B','L','I','C'};
    HRESULT hr;
    IWinHttpRequest *req;
    BSTR method, url, username, password, response = NULL, status_text = NULL, headers = NULL;
    BSTR date, today, connection, value = NULL;
    VARIANT async, empty, timeout, body, body2, proxy_server, bypass_list, data, cp, flags;
    VARIANT_BOOL succeeded;
    LONG status;
    WCHAR todayW[WINHTTP_TIME_FORMAT_BUFSIZE];
    SYSTEMTIME st;
    IStream *stream, *stream2;
    LARGE_INTEGER pos;
    char buf[128];
    WCHAR bufW[128];
    DWORD count;

    GetSystemTime( &st );
    WinHttpTimeFromSystemTime( &st, todayW );

    CoInitialize( NULL );
    hr = CoCreateInstance( &CLSID_WinHttpRequest, NULL, CLSCTX_INPROC_SERVER, &IID_IWinHttpRequest, (void **)&req );
    ok( hr == S_OK, "got %#lx\n", hr );

    V_VT( &empty ) = VT_ERROR;
    V_ERROR( &empty ) = 0xdeadbeef;

    V_VT( &async ) = VT_BOOL;
    V_BOOL( &async ) = VARIANT_FALSE;

    method = SysAllocString( L"POST" );
    url = SysAllocString( L"http://test.winehq.org/tests/post.php" );
    hr = IWinHttpRequest_Open( req, method, url, async );
    ok( hr == S_OK, "got %#lx\n", hr );
    SysFreeString( method );
    SysFreeString( url );

    V_VT( &data ) = VT_BSTR;
    V_BSTR( &data ) = SysAllocString( L"testdata\x80" );
    hr = IWinHttpRequest_Send( req, data );
    ok( hr == S_OK || hr == HRESULT_FROM_WIN32( ERROR_WINHTTP_INVALID_SERVER_RESPONSE ), "got %#lx\n", hr );
    SysFreeString( V_BSTR( &data ) );
    if (hr != S_OK) goto done;

    hr = IWinHttpRequest_Open( req, NULL, NULL, empty );
    ok( hr == E_INVALIDARG, "got %#lx\n", hr );

    method = SysAllocString( L"GET" );
    hr = IWinHttpRequest_Open( req, method, NULL, empty );
    ok( hr == E_INVALIDARG, "got %#lx\n", hr );

    hr = IWinHttpRequest_Open( req, method, NULL, async );
    ok( hr == E_INVALIDARG, "got %#lx\n", hr );

    url = SysAllocString( L"http://test.winehq.org" );
    hr = IWinHttpRequest_Open( req, NULL, url, empty );
    ok( hr == E_INVALIDARG, "got %#lx\n", hr );

    hr = IWinHttpRequest_Abort( req );
    ok( hr == S_OK, "got %#lx\n", hr );

    hr = IWinHttpRequest_Open( req, method, url, empty );
    ok( hr == S_OK, "got %#lx\n", hr );

    hr = IWinHttpRequest_Abort( req );
    ok( hr == S_OK, "got %#lx\n", hr );

    IWinHttpRequest_Release( req );

    hr = CoCreateInstance( &CLSID_WinHttpRequest, NULL, CLSCTX_INPROC_SERVER, &IID_IWinHttpRequest, (void **)&req );
    ok( hr == S_OK, "got %#lx\n", hr );

    SysFreeString( url );
    url = SysAllocString( L"test.winehq.org" );
    hr = IWinHttpRequest_Open( req, method, url, async );
    ok( hr == HRESULT_FROM_WIN32( ERROR_WINHTTP_UNRECOGNIZED_SCHEME ), "got %#lx\n", hr );

    SysFreeString( method );
    method = SysAllocString( L"INVALID" );
    hr = IWinHttpRequest_Open( req, method, url, async );
    ok( hr == HRESULT_FROM_WIN32( ERROR_WINHTTP_UNRECOGNIZED_SCHEME ), "got %#lx\n", hr );

    V_VT( &flags ) = VT_ERROR;
    V_ERROR( &flags ) = 0xdeadbeef;
    hr = IWinHttpRequest_get_Option( req, WinHttpRequestOption_SslErrorIgnoreFlags, &flags );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( V_VT( &flags ) == VT_I4, "got %#x\n", V_VT( &flags ) );
    ok( V_I4( &flags ) == 0, "got %lx\n", V_I4( &flags ) );

    V_VT( &flags ) = VT_I4;
    V_I4( &flags ) = SECURITY_FLAG_IGNORE_UNKNOWN_CA;
    hr = IWinHttpRequest_put_Option( req, WinHttpRequestOption_SslErrorIgnoreFlags, flags );
    ok( hr == S_OK, "got %#lx\n", hr );

    V_VT( &flags ) = VT_ERROR;
    V_ERROR( &flags ) = 0xdeadbeef;
    hr = IWinHttpRequest_get_Option( req, WinHttpRequestOption_SslErrorIgnoreFlags, &flags );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( V_I4( &flags ) == SECURITY_FLAG_IGNORE_UNKNOWN_CA, "got %lx\n", V_I4( &flags ) );

    SysFreeString( method );
    method = SysAllocString( L"GET" );
    SysFreeString( url );
    url = SysAllocString( L"http://test.winehq.org" );
    V_VT( &async ) = VT_ERROR;
    V_ERROR( &async ) = DISP_E_PARAMNOTFOUND;
    hr = IWinHttpRequest_Open( req, method, url, async );
    ok( hr == S_OK, "got %#lx\n", hr );

    V_VT( &cp ) = VT_ERROR;
    V_ERROR( &cp ) = 0xdeadbeef;
    hr = IWinHttpRequest_get_Option( req, WinHttpRequestOption_URLCodePage, &cp );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( V_VT( &cp ) == VT_I4, "got %#x\n", V_VT( &cp ) );
    ok( V_I4( &cp ) == CP_UTF8, "got %ld\n", V_I4( &cp ) );

    V_VT( &cp ) = VT_UI4;
    V_UI4( &cp ) = CP_ACP;
    hr = IWinHttpRequest_put_Option( req, WinHttpRequestOption_URLCodePage, cp );
    ok( hr == S_OK, "got %#lx\n", hr );

    V_VT( &cp ) = VT_ERROR;
    V_ERROR( &cp ) = 0xdeadbeef;
    hr = IWinHttpRequest_get_Option( req, WinHttpRequestOption_URLCodePage, &cp );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( V_VT( &cp ) == VT_I4, "got %#x\n", V_VT( &cp ) );
    ok( V_I4( &cp ) == CP_ACP, "got %ld\n", V_I4( &cp ) );

    value = SysAllocString( L"utf-8" );
    V_VT( &cp ) = VT_BSTR;
    V_BSTR( &cp ) = value;
    hr = IWinHttpRequest_put_Option( req, WinHttpRequestOption_URLCodePage, cp );
    ok( hr == S_OK, "got %#lx\n", hr );
    SysFreeString( value );

    V_VT( &cp ) = VT_ERROR;
    V_ERROR( &cp ) = 0xdeadbeef;
    hr = IWinHttpRequest_get_Option( req, WinHttpRequestOption_URLCodePage, &cp );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( V_VT( &cp ) == VT_I4, "got %#x\n", V_VT( &cp ) );
    ok( V_I4( &cp ) == CP_UTF8, "got %ld\n", V_I4( &cp ) );

    V_VT( &flags ) = VT_ERROR;
    V_ERROR( &flags ) = 0xdeadbeef;
    hr = IWinHttpRequest_get_Option( req, WinHttpRequestOption_SslErrorIgnoreFlags, &flags );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( V_I4( &flags ) == SECURITY_FLAG_IGNORE_UNKNOWN_CA, "got %lx\n", V_I4( &flags ) );

    V_VT( &flags ) = VT_I4;
    V_I4( &flags ) = 0x321;
    hr = IWinHttpRequest_put_Option( req, WinHttpRequestOption_SslErrorIgnoreFlags, flags );
    ok( hr == E_INVALIDARG, "got %#lx\n", hr );

    V_VT( &flags ) = VT_UI4;
    V_UI4( &flags ) = 0x123;
    hr = IWinHttpRequest_put_Option( req, WinHttpRequestOption_SslErrorIgnoreFlags, flags );
    ok( hr == E_INVALIDARG, "got %#lx\n", hr );

    V_VT( &flags ) = VT_UI4;
    V_UI4( &flags ) = SECURITY_FLAG_IGNORE_CERT_DATE_INVALID;
    hr = IWinHttpRequest_put_Option( req, WinHttpRequestOption_SslErrorIgnoreFlags, flags);
    ok( hr == S_OK, "got %#lx\n", hr );

    V_VT( &flags ) = VT_ERROR;
    V_ERROR( &flags ) = 0xdeadbeef;
    hr = IWinHttpRequest_get_Option( req, WinHttpRequestOption_SslErrorIgnoreFlags, &flags );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( V_I4( &flags ) == SECURITY_FLAG_IGNORE_CERT_DATE_INVALID, "got %lx\n", V_I4( &flags ) );

    V_VT( &flags ) = VT_I4;
    V_I4( &flags ) = SECURITY_FLAG_IGNORE_UNKNOWN_CA|SECURITY_FLAG_IGNORE_CERT_WRONG_USAGE;
    hr = IWinHttpRequest_put_Option( req, WinHttpRequestOption_SslErrorIgnoreFlags, flags );
    ok( hr == S_OK, "got %#lx\n", hr );

    V_VT( &flags ) = VT_ERROR;
    V_ERROR( &flags ) = 0xdeadbeef;
    hr = IWinHttpRequest_get_Option( req, WinHttpRequestOption_SslErrorIgnoreFlags, &flags );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( V_I4( &flags ) == (SECURITY_FLAG_IGNORE_UNKNOWN_CA|SECURITY_FLAG_IGNORE_CERT_WRONG_USAGE), "got %lx\n", V_I4( &flags ) );

    hr = IWinHttpRequest_Abort( req );
    ok( hr == S_OK, "got %#lx\n", hr );

    hr = IWinHttpRequest_Send( req, empty );
    ok( hr == HRESULT_FROM_WIN32( ERROR_WINHTTP_CANNOT_CALL_BEFORE_OPEN ), "got %#lx\n", hr );

    hr = IWinHttpRequest_Abort( req );
    ok( hr == S_OK, "got %#lx\n", hr );

    IWinHttpRequest_Release( req );

    hr = CoCreateInstance( &CLSID_WinHttpRequest, NULL, CLSCTX_INPROC_SERVER, &IID_IWinHttpRequest, (void **)&req );
    ok( hr == S_OK, "got %#lx\n", hr );

    hr = IWinHttpRequest_get_ResponseText( req, NULL );
    ok( hr == E_INVALIDARG, "got %#lx\n", hr );

    hr = IWinHttpRequest_get_ResponseText( req, &response );
    ok( hr == HRESULT_FROM_WIN32( ERROR_WINHTTP_CANNOT_CALL_BEFORE_SEND ), "got %#lx\n", hr );

    hr = IWinHttpRequest_get_Status( req, NULL );
    ok( hr == E_INVALIDARG, "got %#lx\n", hr );

    hr = IWinHttpRequest_get_Status( req, &status );
    ok( hr == HRESULT_FROM_WIN32( ERROR_WINHTTP_CANNOT_CALL_BEFORE_SEND ), "got %#lx\n", hr );

    hr = IWinHttpRequest_get_StatusText( req, NULL );
    ok( hr == E_INVALIDARG, "got %#lx\n", hr );

    hr = IWinHttpRequest_get_StatusText( req, &status_text );
    ok( hr == HRESULT_FROM_WIN32( ERROR_WINHTTP_CANNOT_CALL_BEFORE_SEND ), "got %#lx\n", hr );

    hr = IWinHttpRequest_get_ResponseBody( req, NULL );
    ok( hr == E_INVALIDARG, "got %#lx\n", hr );

    hr = IWinHttpRequest_SetTimeouts( req, 10000, 10000, 10000, 10000 );
    ok( hr == S_OK, "got %#lx\n", hr );

    hr = IWinHttpRequest_SetCredentials( req, NULL, NULL, 0xdeadbeef );
    ok( hr == HRESULT_FROM_WIN32( ERROR_WINHTTP_CANNOT_CALL_BEFORE_OPEN ), "got %#lx\n", hr );

    VariantInit( &proxy_server );
    V_VT( &proxy_server ) = VT_ERROR;
    VariantInit( &bypass_list );
    V_VT( &bypass_list ) = VT_ERROR;
    hr = IWinHttpRequest_SetProxy( req, HTTPREQUEST_PROXYSETTING_DIRECT, proxy_server, bypass_list );
    ok( hr == S_OK, "got %#lx\n", hr );

    hr = IWinHttpRequest_SetProxy( req, HTTPREQUEST_PROXYSETTING_PROXY, proxy_server, bypass_list );
    ok( hr == S_OK, "got %#lx\n", hr );

    hr = IWinHttpRequest_SetProxy( req, HTTPREQUEST_PROXYSETTING_DIRECT, proxy_server, bypass_list );
    ok( hr == S_OK, "got %#lx\n", hr );

    hr = IWinHttpRequest_GetAllResponseHeaders( req, NULL );
    ok( hr == E_INVALIDARG, "got %#lx\n", hr );

    hr = IWinHttpRequest_GetAllResponseHeaders( req, &headers );
    ok( hr == HRESULT_FROM_WIN32( ERROR_WINHTTP_CANNOT_CALL_BEFORE_SEND ), "got %#lx\n", hr );

    hr = IWinHttpRequest_GetResponseHeader( req, NULL, NULL );
    ok( hr == HRESULT_FROM_WIN32( ERROR_WINHTTP_CANNOT_CALL_BEFORE_SEND ), "got %#lx\n", hr );

    connection = SysAllocString( L"Connection" );
    hr = IWinHttpRequest_GetResponseHeader( req, connection, NULL );
    ok( hr == HRESULT_FROM_WIN32( ERROR_WINHTTP_CANNOT_CALL_BEFORE_SEND ), "got %#lx\n", hr );

    hr = IWinHttpRequest_GetResponseHeader( req, connection, &value );
    ok( hr == HRESULT_FROM_WIN32( ERROR_WINHTTP_CANNOT_CALL_BEFORE_SEND ), "got %#lx\n", hr );

    hr = IWinHttpRequest_SetRequestHeader( req, NULL, NULL );
    ok( hr == E_INVALIDARG, "got %#lx\n", hr );

    date = SysAllocString( L"Date" );
    hr = IWinHttpRequest_SetRequestHeader( req, date, NULL );
    ok( hr == HRESULT_FROM_WIN32( ERROR_WINHTTP_CANNOT_CALL_BEFORE_OPEN ), "got %#lx\n", hr );

    today = SysAllocString( todayW );
    hr = IWinHttpRequest_SetRequestHeader( req, date, today );
    ok( hr == HRESULT_FROM_WIN32( ERROR_WINHTTP_CANNOT_CALL_BEFORE_OPEN ), "got %#lx\n", hr );

    hr = IWinHttpRequest_SetAutoLogonPolicy( req, 0xdeadbeef );
    ok( hr == E_INVALIDARG, "got %#lx\n", hr );

    hr = IWinHttpRequest_SetAutoLogonPolicy( req, AutoLogonPolicy_OnlyIfBypassProxy );
    ok( hr == S_OK, "got %#lx\n", hr );

    SysFreeString( method );
    method = SysAllocString( L"GET" );
    SysFreeString( url );
    url = SysAllocString( L"http://test.winehq.org" );
    hr = IWinHttpRequest_Open( req, method, url, async );
    ok( hr == S_OK, "got %#lx\n", hr );

    hr = IWinHttpRequest_get_ResponseText( req, NULL );
    ok( hr == E_INVALIDARG, "got %#lx\n", hr );

    hr = IWinHttpRequest_get_ResponseText( req, &response );
    ok( hr == HRESULT_FROM_WIN32( ERROR_WINHTTP_CANNOT_CALL_BEFORE_SEND ), "got %#lx\n", hr );

    hr = IWinHttpRequest_get_Status( req, &status );
    ok( hr == HRESULT_FROM_WIN32( ERROR_WINHTTP_CANNOT_CALL_BEFORE_SEND ), "got %#lx\n", hr );

    hr = IWinHttpRequest_get_StatusText( req, &status_text );
    ok( hr == HRESULT_FROM_WIN32( ERROR_WINHTTP_CANNOT_CALL_BEFORE_SEND ), "got %#lx\n", hr );

    hr = IWinHttpRequest_get_ResponseBody( req, NULL );
    ok( hr == E_INVALIDARG, "got %#lx\n", hr );

    hr = IWinHttpRequest_SetTimeouts( req, 10000, 10000, 10000, 10000 );
    ok( hr == S_OK, "got %#lx\n", hr );

    hr = IWinHttpRequest_SetCredentials( req, NULL, NULL, 0xdeadbeef );
    ok( hr == E_INVALIDARG, "got %#lx\n", hr );

    username = SysAllocString( L"username" );
    hr = IWinHttpRequest_SetCredentials( req, username, NULL, 0xdeadbeef );
    ok( hr == E_INVALIDARG, "got %#lx\n", hr );

    password = SysAllocString( L"password" );
    hr = IWinHttpRequest_SetCredentials( req, NULL, password, 0xdeadbeef );
    ok( hr == E_INVALIDARG, "got %#lx\n", hr );

    hr = IWinHttpRequest_SetCredentials( req, username, password, 0xdeadbeef );
    ok( hr == E_INVALIDARG, "got %#lx\n", hr );

    hr = IWinHttpRequest_SetCredentials( req, NULL, password, HTTPREQUEST_SETCREDENTIALS_FOR_SERVER );
    ok( hr == E_INVALIDARG, "got %#lx\n", hr );

    hr = IWinHttpRequest_SetCredentials( req, username, password, HTTPREQUEST_SETCREDENTIALS_FOR_SERVER );
    ok( hr == S_OK, "got %#lx\n", hr );

    V_VT( &flags ) = VT_I4;
    V_I4( &flags ) = SECURITY_FLAG_IGNORE_UNKNOWN_CA|SECURITY_FLAG_IGNORE_CERT_WRONG_USAGE;
    hr = IWinHttpRequest_put_Option( req, WinHttpRequestOption_SslErrorIgnoreFlags, flags );
    ok( hr == S_OK, "got %#lx\n", hr );

    V_VT( &proxy_server ) = VT_BSTR;
    V_BSTR( &proxy_server ) = SysAllocString( L"proxyserver" );
    V_VT( &bypass_list ) = VT_BSTR;
    V_BSTR( &bypass_list ) = SysAllocString( L"bypasslist" );
    hr = IWinHttpRequest_SetProxy( req, HTTPREQUEST_PROXYSETTING_PROXY, proxy_server, bypass_list );
    ok( hr == S_OK, "got %#lx\n", hr );

    hr = IWinHttpRequest_SetProxy( req, 0xdeadbeef, proxy_server, bypass_list );
    ok( hr == E_INVALIDARG, "got %#lx\n", hr );

    hr = IWinHttpRequest_SetProxy( req, HTTPREQUEST_PROXYSETTING_DIRECT, proxy_server, bypass_list );
    ok( hr == S_OK, "got %#lx\n", hr );

    hr = IWinHttpRequest_GetAllResponseHeaders( req, &headers );
    ok( hr == HRESULT_FROM_WIN32( ERROR_WINHTTP_CANNOT_CALL_BEFORE_SEND ), "got %#lx\n", hr );

    hr = IWinHttpRequest_GetResponseHeader( req, connection, &value );
    ok( hr == HRESULT_FROM_WIN32( ERROR_WINHTTP_CANNOT_CALL_BEFORE_SEND ), "got %#lx\n", hr );

    hr = IWinHttpRequest_SetRequestHeader( req, date, today );
    ok( hr == S_OK, "got %#lx\n", hr );

    hr = IWinHttpRequest_SetRequestHeader( req, date, NULL );
    ok( hr == S_OK, "got %#lx\n", hr );

    hr = IWinHttpRequest_SetAutoLogonPolicy( req, AutoLogonPolicy_OnlyIfBypassProxy );
    ok( hr == S_OK, "got %#lx\n", hr );

    hr = IWinHttpRequest_Send( req, empty );
    ok( hr == S_OK, "got %#lx\n", hr );

    hr = IWinHttpRequest_Send( req, empty );
    ok( hr == S_OK, "got %#lx\n", hr );

    V_VT( &flags ) = VT_ERROR;
    V_ERROR( &flags ) = 0xdeadbeef;
    hr = IWinHttpRequest_get_Option( req, WinHttpRequestOption_SslErrorIgnoreFlags, &flags );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( V_I4( &flags ) == (SECURITY_FLAG_IGNORE_UNKNOWN_CA|SECURITY_FLAG_IGNORE_CERT_WRONG_USAGE), "got %lx\n", V_I4( &flags ) );

    hr = IWinHttpRequest_get_ResponseText( req, NULL );
    ok( hr == E_INVALIDARG, "got %#lx\n", hr );

    hr = IWinHttpRequest_get_ResponseText( req, &response );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( !memcmp(response, data_start, sizeof(data_start)), "got %s\n", wine_dbgstr_wn(response, 32) );
    SysFreeString( response );

    hr = IWinHttpRequest_get_Status( req, NULL );
    ok( hr == E_INVALIDARG, "got %#lx\n", hr );

    status = 0;
    hr = IWinHttpRequest_get_Status( req, &status );
    ok( hr == S_OK, "got %#lx\n", hr );
    trace("Status = %lu\n", status);

    hr = IWinHttpRequest_get_StatusText( req, NULL );
    ok( hr == E_INVALIDARG, "got %#lx\n", hr );

    hr = IWinHttpRequest_get_StatusText( req, &status_text );
    ok( hr == S_OK, "got %#lx\n", hr );
    trace("StatusText=%s\n", wine_dbgstr_w(status_text));
    SysFreeString( status_text );

    hr = IWinHttpRequest_get_ResponseBody( req, NULL );
    ok( hr == E_INVALIDARG, "got %#lx\n", hr );

    hr = IWinHttpRequest_SetCredentials( req, username, password, HTTPREQUEST_SETCREDENTIALS_FOR_SERVER );
    ok( hr == S_OK, "got %#lx\n", hr );

    hr = IWinHttpRequest_SetProxy( req, HTTPREQUEST_PROXYSETTING_PROXY, proxy_server, bypass_list );
    ok( hr == S_OK, "got %#lx\n", hr );

    hr = IWinHttpRequest_SetProxy( req, HTTPREQUEST_PROXYSETTING_DIRECT, proxy_server, bypass_list );
    ok( hr == S_OK, "got %#lx\n", hr );

    hr = IWinHttpRequest_GetAllResponseHeaders( req, NULL );
    ok( hr == E_INVALIDARG, "got %#lx\n", hr );

    hr = IWinHttpRequest_GetAllResponseHeaders( req, &headers );
    ok( hr == S_OK, "got %#lx\n", hr );
    SysFreeString( headers );

    hr = IWinHttpRequest_GetResponseHeader( req, NULL, NULL );
    ok( hr == E_INVALIDARG, "got %#lx\n", hr );

    hr = IWinHttpRequest_GetResponseHeader( req, connection, NULL );
    ok( hr == E_INVALIDARG, "got %#lx\n", hr );

    hr = IWinHttpRequest_GetResponseHeader( req, connection, &value );
    ok( hr == S_OK, "got %#lx\n", hr );
    SysFreeString( value );

    hr = IWinHttpRequest_SetRequestHeader( req, date, today );
    ok( hr == HRESULT_FROM_WIN32( ERROR_WINHTTP_CANNOT_CALL_AFTER_SEND ), "got %#lx\n", hr );

    hr = IWinHttpRequest_SetAutoLogonPolicy( req, AutoLogonPolicy_OnlyIfBypassProxy );
    ok( hr == S_OK, "got %#lx\n", hr );

    VariantInit( &timeout );
    V_VT( &timeout ) = VT_I4;
    V_I4( &timeout ) = 10;
    hr = IWinHttpRequest_WaitForResponse( req, timeout, &succeeded );
    ok( hr == S_OK, "got %#lx\n", hr );

    hr = IWinHttpRequest_get_Status( req, &status );
    ok( hr == S_OK, "got %#lx\n", hr );

    hr = IWinHttpRequest_get_StatusText( req, &status_text );
    ok( hr == S_OK, "got %#lx\n", hr );
    SysFreeString( status_text );

    hr = IWinHttpRequest_SetCredentials( req, username, password, HTTPREQUEST_SETCREDENTIALS_FOR_SERVER );
    ok( hr == S_OK, "got %#lx\n", hr );

    hr = IWinHttpRequest_SetProxy( req, HTTPREQUEST_PROXYSETTING_PROXY, proxy_server, bypass_list );
    ok( hr == S_OK, "got %#lx\n", hr );

    hr = IWinHttpRequest_SetProxy( req, HTTPREQUEST_PROXYSETTING_DIRECT, proxy_server, bypass_list );
    ok( hr == S_OK, "got %#lx\n", hr );

    hr = IWinHttpRequest_Send( req, empty );
    ok( hr == S_OK, "got %#lx\n", hr );

    hr = IWinHttpRequest_get_ResponseText( req, NULL );
    ok( hr == E_INVALIDARG, "got %#lx\n", hr );

    hr = IWinHttpRequest_get_ResponseText( req, &response );
    ok( hr == S_OK, "got %#lx\n", hr );
    SysFreeString( response );

    hr = IWinHttpRequest_get_ResponseBody( req, NULL );
    ok( hr == E_INVALIDARG, "got %#lx\n", hr );

    VariantInit( &body );
    V_VT( &body ) = VT_ERROR;
    hr = IWinHttpRequest_get_ResponseBody( req, &body );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( V_VT( &body ) == (VT_ARRAY|VT_UI1), "got %#x\n", V_VT( &body ) );

    hr = VariantClear( &body );
    ok( hr == S_OK, "got %#lx\n", hr );

    VariantInit( &body );
    V_VT( &body ) = VT_ERROR;
    hr = IWinHttpRequest_get_ResponseStream( req, &body );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( V_VT( &body ) == VT_UNKNOWN, "got %#x\n", V_VT( &body ) );

    hr = IUnknown_QueryInterface( V_UNKNOWN( &body ), &IID_IStream, (void **)&stream );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( V_UNKNOWN( &body ) == (IUnknown *)stream, "got different interface pointer\n" );

    buf[0] = 0;
    count = 0xdeadbeef;
    hr = IStream_Read( stream, buf, 128, &count );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( count != 0xdeadbeef, "count not set\n" );
    ok( buf[0], "no data\n" );

    VariantInit( &body2 );
    V_VT( &body2 ) = VT_ERROR;
    hr = IWinHttpRequest_get_ResponseStream( req, &body2 );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( V_VT( &body2 ) == VT_UNKNOWN, "got %#x\n", V_VT( &body2 ) );
    ok( V_UNKNOWN( &body ) != V_UNKNOWN( &body2 ), "got same interface pointer\n" );

    hr = IUnknown_QueryInterface( V_UNKNOWN( &body2 ), &IID_IStream, (void **)&stream2 );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( V_UNKNOWN( &body2 ) == (IUnknown *)stream2, "got different interface pointer\n" );
    IStream_Release( stream2 );

    hr = VariantClear( &body );
    ok( hr == S_OK, "got %#lx\n", hr );

    hr = VariantClear( &body2 );
    ok( hr == S_OK, "got %#lx\n", hr );

    hr = IWinHttpRequest_SetProxy( req, HTTPREQUEST_PROXYSETTING_PROXY, proxy_server, bypass_list );
    ok( hr == S_OK, "got %#lx\n", hr );

    hr = IWinHttpRequest_SetProxy( req, HTTPREQUEST_PROXYSETTING_DIRECT, proxy_server, bypass_list );
    ok( hr == S_OK, "got %#lx\n", hr );

    hr = IWinHttpRequest_GetAllResponseHeaders( req, &headers );
    ok( hr == S_OK, "got %#lx\n", hr );
    SysFreeString( headers );

    hr = IWinHttpRequest_GetResponseHeader( req, connection, &value );
    ok( hr == S_OK, "got %#lx\n", hr );
    SysFreeString( value );

    hr = IWinHttpRequest_SetRequestHeader( req, date, today );
    ok( hr == HRESULT_FROM_WIN32( ERROR_WINHTTP_CANNOT_CALL_AFTER_SEND ), "got %#lx\n", hr );

    hr = IWinHttpRequest_SetAutoLogonPolicy( req, AutoLogonPolicy_OnlyIfBypassProxy );
    ok( hr == S_OK, "got %#lx\n", hr );

    hr = IWinHttpRequest_Send( req, empty );
    ok( hr == S_OK, "got %#lx\n", hr );

    hr = IWinHttpRequest_Abort( req );
    ok( hr == S_OK, "got %#lx\n", hr );

    hr = IWinHttpRequest_Abort( req );
    ok( hr == S_OK, "got %#lx\n", hr );

    IWinHttpRequest_Release( req );

    pos.QuadPart = 0;
    hr = IStream_Seek( stream, pos, STREAM_SEEK_SET, NULL );
    ok( hr == S_OK, "got %#lx\n", hr );

    buf[0] = 0;
    count = 0xdeadbeef;
    hr = IStream_Read( stream, buf, 128, &count );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( count != 0xdeadbeef, "count not set\n" );
    ok( buf[0], "no data\n" );
    IStream_Release( stream );

    hr = CoCreateInstance( &CLSID_WinHttpRequest, NULL, CLSCTX_INPROC_SERVER, &IID_IWinHttpRequest, (void **)&req );
    ok( hr == S_OK, "got %#lx\n", hr );

    V_VT( &async ) = VT_I4;
    V_I4( &async ) = 1;
    hr = IWinHttpRequest_Open( req, method, url, async );
    ok( hr == S_OK, "got %#lx\n", hr );

    hr = IWinHttpRequest_Send( req, empty );
    ok( hr == S_OK, "got %#lx\n", hr );

    hr = IWinHttpRequest_WaitForResponse( req, timeout, &succeeded );
    ok( hr == S_OK, "got %#lx\n", hr );

    IWinHttpRequest_Release( req );

    SysFreeString( method );
    SysFreeString( url );
    SysFreeString( username );
    SysFreeString( password );
    SysFreeString( connection );
    SysFreeString( date );
    SysFreeString( today );
    VariantClear( &proxy_server );
    VariantClear( &bypass_list );

    hr = CoCreateInstance( &CLSID_WinHttpRequest, NULL, CLSCTX_INPROC_SERVER, &IID_IWinHttpRequest, (void **)&req );
    ok( hr == S_OK, "got %#lx\n", hr );

    url = SysAllocString( L"https://test.winehq.org:443" );
    method = SysAllocString( L"POST" );
    V_VT( &async ) = VT_BOOL;
    V_BOOL( &async ) = VARIANT_FALSE;
    hr = IWinHttpRequest_Open( req, method, url, async );
    ok( hr == S_OK, "got %#lx\n", hr );
    SysFreeString( method );
    SysFreeString( url );

    hr = IWinHttpRequest_Send( req, empty );
    ok( hr == S_OK || hr == HRESULT_FROM_WIN32( ERROR_WINHTTP_INVALID_SERVER_RESPONSE ), "got %#lx\n", hr );
    if (hr != S_OK) goto done;

    hr = IWinHttpRequest_get_ResponseText( req, &response );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( !memcmp(response, data_start, sizeof(data_start)), "got %s\n", wine_dbgstr_wn(response, 32) );
    SysFreeString( response );

    IWinHttpRequest_Release( req );

    hr = CoCreateInstance( &CLSID_WinHttpRequest, NULL, CLSCTX_INPROC_SERVER, &IID_IWinHttpRequest, (void **)&req );
    ok( hr == S_OK, "got %#lx\n", hr );

    sprintf( buf, "http://localhost:%d/auth", port );
    MultiByteToWideChar( CP_ACP, 0, buf, -1, bufW, ARRAY_SIZE( bufW ));
    url = SysAllocString( bufW );
    method = SysAllocString( L"POST" );
    V_VT( &async ) = VT_BOOL;
    V_BOOL( &async ) = VARIANT_FALSE;
    hr = IWinHttpRequest_Open( req, method, url, async );
    ok( hr == S_OK, "got %#lx\n", hr );
    SysFreeString( method );
    SysFreeString( url );

    hr = IWinHttpRequest_get_Status( req, &status );
    ok( hr == HRESULT_FROM_WIN32( ERROR_WINHTTP_CANNOT_CALL_BEFORE_SEND ), "got %#lx\n", hr );

    V_VT( &data ) = VT_BSTR;
    V_BSTR( &data ) = SysAllocString( L"testdata\x80" );
    hr = IWinHttpRequest_Send( req, data );
    ok( hr == S_OK, "got %#lx\n", hr );
    SysFreeString( V_BSTR( &data ) );

    hr = IWinHttpRequest_get_ResponseText( req, &response );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( !memcmp( response, L"Unauthorized", sizeof(L"Unauthorized") ), "got %s\n", wine_dbgstr_w(response) );
    SysFreeString( response );

    status = 0xdeadbeef;
    hr = IWinHttpRequest_get_Status( req, &status );
    ok( hr == S_OK, "got %#lx\n", hr );
    ok( status == HTTP_STATUS_DENIED, "got %lu\n", status );

done:
    IWinHttpRequest_Release( req );
    CoUninitialize();
}

static void request_get_property(IWinHttpRequest *request, int property, VARIANT *ret)
{
    DISPPARAMS params;
    VARIANT arg;
    HRESULT hr;

    memset(&params, 0, sizeof(params));
    params.cNamedArgs = 0;
    params.rgdispidNamedArgs = NULL;
    params.cArgs = 1;
    params.rgvarg = &arg;
    VariantInit(&arg);
    V_VT(&arg) = VT_I4;
    V_I4(&arg) = property;
    VariantInit(ret);
    hr = IWinHttpRequest_Invoke(request, DISPID_HTTPREQUEST_OPTION, &IID_NULL, 0,
                                DISPATCH_PROPERTYGET, &params, ret, NULL, NULL);
    ok(hr == S_OK, "error %#lx\n", hr);
}

static void test_IWinHttpRequest_Invoke(void)
{
    WCHAR openW[] = {'O','p','e','n',0};
    WCHAR optionW[] = {'O','p','t','i','o','n',0};
    OLECHAR *open = openW, *option = optionW;
    BSTR utf8;
    CLSID clsid;
    IWinHttpRequest *request;
    IDispatch *dispatch;
    DISPID id;
    DISPPARAMS params;
    VARIANT arg[3], ret;
    UINT err;
    BOOL bret;
    HRESULT hr;

    CoInitialize(NULL);

    hr = CLSIDFromProgID(L"WinHttp.WinHttpRequest.5.1", &clsid);
    ok(hr == S_OK, "CLSIDFromProgID error %#lx\n", hr);
    bret = IsEqualIID(&clsid, &CLSID_WinHttpRequest);
    ok(bret || broken(!bret) /* win2003 */, "not expected %s\n", wine_dbgstr_guid(&clsid));

    hr = CoCreateInstance(&CLSID_WinHttpRequest, 0, CLSCTX_INPROC_SERVER, &IID_IUnknown, (void **)&request);
    ok(hr == S_OK, "error %#lx\n", hr);

    hr = IWinHttpRequest_QueryInterface(request, &IID_IDispatch, (void **)&dispatch);
    ok(hr == S_OK, "error %#lx\n", hr);
    IDispatch_Release(dispatch);

    hr = IWinHttpRequest_GetIDsOfNames(request, &IID_NULL, &open, 1, 0x0409, &id);
    ok(hr == S_OK, "error %#lx\n", hr);
    ok(id == DISPID_HTTPREQUEST_OPEN, "expected DISPID_HTTPREQUEST_OPEN, got %lu\n", id);

    hr = IWinHttpRequest_GetIDsOfNames(request, &IID_NULL, &option, 1, 0x0409, &id);
    ok(hr == S_OK, "error %#lx\n", hr);
    ok(id == DISPID_HTTPREQUEST_OPTION, "expected DISPID_HTTPREQUEST_OPTION, got %lu\n", id);

    request_get_property(request, WinHttpRequestOption_URLCodePage, &ret);
    ok(V_VT(&ret) == VT_I4, "expected VT_I4, got %#x\n", V_VT(&ret));
    ok(V_I4(&ret) == CP_UTF8, "expected CP_UTF8, got %ld\n", V_I4(&ret));

    memset(&params, 0, sizeof(params));
    params.cArgs = 2;
    params.cNamedArgs = 0;
    params.rgvarg = arg;
    V_VT(&arg[0]) = VT_I4;
    V_I4(&arg[0]) = 1252;
    V_VT(&arg[1]) = VT_R8;
    V_R8(&arg[1]) = 2.0; /* WinHttpRequestOption_URLCodePage */
    VariantInit(&ret);
    hr = IWinHttpRequest_Invoke(request, DISPID_HTTPREQUEST_OPTION, &IID_NULL, 0,
                                DISPATCH_METHOD, &params, NULL, NULL, &err);
    ok(hr == S_OK, "error %#lx\n", hr);

    request_get_property(request, WinHttpRequestOption_URLCodePage, &ret);
    ok(V_VT(&ret) == VT_I4, "expected VT_I4, got %#x\n", V_VT(&ret));
    ok(V_I4(&ret) == CP_UTF8, "expected CP_UTF8, got %ld\n", V_I4(&ret));

    memset(&params, 0, sizeof(params));
    params.cArgs = 2;
    params.cNamedArgs = 0;
    params.rgvarg = arg;
    V_VT(&arg[0]) = VT_I4;
    V_I4(&arg[0]) = 1252;
    V_VT(&arg[1]) = VT_R8;
    V_R8(&arg[1]) = 2.0; /* WinHttpRequestOption_URLCodePage */
    VariantInit(&ret);
    hr = IWinHttpRequest_Invoke(request, DISPID_HTTPREQUEST_OPTION, &IID_NULL, 0,
                                DISPATCH_METHOD | DISPATCH_PROPERTYPUT, &params, NULL, NULL, &err);
    ok(hr == S_OK, "error %#lx\n", hr);

    request_get_property(request, WinHttpRequestOption_URLCodePage, &ret);
    ok(V_VT(&ret) == VT_I4, "expected VT_I4, got %#x\n", V_VT(&ret));
    ok(V_I4(&ret) == CP_UTF8, "expected CP_UTF8, got %ld\n", V_I4(&ret));

    memset(&params, 0, sizeof(params));
    params.cArgs = 2;
    params.cNamedArgs = 0;
    params.rgvarg = arg;
    V_VT(&arg[0]) = VT_I4;
    V_I4(&arg[0]) = 1252;
    V_VT(&arg[1]) = VT_R8;
    V_R8(&arg[1]) = 2.0; /* WinHttpRequestOption_URLCodePage */
    VariantInit(&ret);
    hr = IWinHttpRequest_Invoke(request, DISPID_HTTPREQUEST_OPTION, &IID_NULL, 0,
                                DISPATCH_PROPERTYPUT, &params, NULL, NULL, &err);
    ok(hr == S_OK, "error %#lx\n", hr);

    request_get_property(request, WinHttpRequestOption_URLCodePage, &ret);
    ok(V_VT(&ret) == VT_I4, "expected VT_I4, got %#x\n", V_VT(&ret));
    ok(V_I4(&ret) == 1252, "expected 1252, got %ld\n", V_I4(&ret));

    memset(&params, 0, sizeof(params));
    params.cArgs = 2;
    params.cNamedArgs = 0;
    params.rgvarg = arg;
    V_VT(&arg[0]) = VT_BSTR;
    utf8 = SysAllocString(L"UTF-8");
    V_BSTR(&arg[0]) = utf8;
    V_VT(&arg[1]) = VT_R8;
    V_R8(&arg[1]) = 2.0; /* WinHttpRequestOption_URLCodePage */
    hr = IWinHttpRequest_Invoke(request, id, &IID_NULL, 0, DISPATCH_METHOD, &params, NULL, NULL, &err);
    ok(hr == S_OK, "error %#lx\n", hr);

    request_get_property(request, WinHttpRequestOption_URLCodePage, &ret);
    ok(V_VT(&ret) == VT_I4, "expected VT_I4, got %#x\n", V_VT(&ret));
    ok(V_I4(&ret) == 1252, "expected 1252, got %ld\n", V_I4(&ret));

    VariantInit(&ret);
    hr = IWinHttpRequest_Invoke(request, id, &IID_NULL, 0, DISPATCH_METHOD, &params, &ret, NULL, &err);
    ok(hr == S_OK, "error %#lx\n", hr);

    request_get_property(request, WinHttpRequestOption_URLCodePage, &ret);
    ok(V_VT(&ret) == VT_I4, "expected VT_I4, got %#x\n", V_VT(&ret));
    ok(V_I4(&ret) == 1252, "expected 1252, got %ld\n", V_I4(&ret));

    VariantInit(&ret);
    hr = IWinHttpRequest_Invoke(request, id, &IID_NULL, 0, DISPATCH_PROPERTYPUT, &params, &ret, NULL, &err);
    ok(hr == S_OK, "error %#lx\n", hr);

    request_get_property(request, WinHttpRequestOption_URLCodePage, &ret);
    ok(V_VT(&ret) == VT_I4, "expected VT_I4, got %#x\n", V_VT(&ret));
    ok(V_I4(&ret) == CP_UTF8, "expected CP_UTF8, got %ld\n", V_I4(&ret));

    hr = IWinHttpRequest_Invoke(request, DISPID_HTTPREQUEST_OPTION, &IID_NULL, 0, DISPATCH_PROPERTYPUT, &params, NULL, NULL, NULL);
    ok(hr == S_OK, "error %#lx\n", hr);

    hr = IWinHttpRequest_Invoke(request, 255, &IID_NULL, 0, DISPATCH_PROPERTYPUT, &params, NULL, NULL, NULL);
    ok(hr == DISP_E_MEMBERNOTFOUND, "error %#lx\n", hr);

    VariantInit(&ret);
    hr = IWinHttpRequest_Invoke(request, DISPID_HTTPREQUEST_OPTION, &IID_IUnknown, 0, DISPATCH_PROPERTYPUT, &params, &ret, NULL, &err);
    ok(hr == DISP_E_UNKNOWNINTERFACE, "error %#lx\n", hr);

    VariantInit(&ret);
    if (0) /* crashes */
        hr = IWinHttpRequest_Invoke(request, DISPID_HTTPREQUEST_OPTION, &IID_NULL, 0, DISPATCH_PROPERTYPUT, NULL, &ret, NULL, &err);

    params.cArgs = 1;
    hr = IWinHttpRequest_Invoke(request, DISPID_HTTPREQUEST_OPTION, &IID_NULL, 0, DISPATCH_PROPERTYPUT, &params, &ret, NULL, &err);
    ok(hr == DISP_E_TYPEMISMATCH, "error %#lx\n", hr);

    VariantInit(&arg[2]);
    params.cArgs = 3;
    hr = IWinHttpRequest_Invoke(request, DISPID_HTTPREQUEST_OPTION, &IID_NULL, 0, DISPATCH_PROPERTYPUT, &params, &ret, NULL, &err);
    todo_wine
    ok(hr == S_OK, "error %#lx\n", hr);

    VariantInit(&arg[0]);
    VariantInit(&arg[1]);
    VariantInit(&arg[2]);

    params.cArgs = 1;
    V_VT(&arg[0]) = VT_I4;
    V_I4(&arg[0]) = WinHttpRequestOption_URLCodePage;
    hr = IWinHttpRequest_Invoke(request, DISPID_HTTPREQUEST_OPTION, &IID_NULL, 0, DISPATCH_PROPERTYGET, &params, NULL, NULL, NULL);
    ok(hr == S_OK, "error %#lx\n", hr);

    V_VT(&ret) = 0xdead;
    V_I4(&ret) = 0xbeef;
    hr = IWinHttpRequest_Invoke(request, DISPID_HTTPREQUEST_OPTION, &IID_NULL, 0, DISPATCH_METHOD|DISPATCH_PROPERTYGET, &params, &ret, NULL, NULL);
    ok(hr == S_OK, "error %#lx\n", hr);
    ok(V_VT(&ret) == VT_I4, "expected VT_I4, got %#x\n", V_VT(&ret));
    ok(V_I4(&ret) == CP_UTF8, "expected CP_UTF8, got %ld\n", V_I4(&ret));

    V_VT(&ret) = 0xdead;
    V_I4(&ret) = 0xbeef;
    hr = IWinHttpRequest_Invoke(request, DISPID_HTTPREQUEST_OPTION, &IID_NULL, 0, DISPATCH_METHOD, &params, &ret, NULL, NULL);
    ok(hr == S_OK, "error %#lx\n", hr);
    ok(V_VT(&ret) == VT_I4, "expected VT_I4, got %#x\n", V_VT(&ret));
    ok(V_I4(&ret) == CP_UTF8, "expected CP_UTF8, got %ld\n", V_I4(&ret));

    hr = IWinHttpRequest_Invoke(request, DISPID_HTTPREQUEST_OPTION, &IID_NULL, 0, DISPATCH_METHOD|DISPATCH_PROPERTYGET, &params, NULL, NULL, NULL);
    ok(hr == S_OK, "error %#lx\n", hr);

    V_VT(&ret) = 0xdead;
    V_I4(&ret) = 0xbeef;
    hr = IWinHttpRequest_Invoke(request, DISPID_HTTPREQUEST_OPTION, &IID_NULL, 0, 0, &params, &ret, NULL, NULL);
    ok(hr == S_OK, "error %#lx\n", hr);
    ok(V_VT(&ret) == VT_EMPTY, "expected VT_EMPTY, got %#x\n", V_VT(&ret));
    ok(V_I4(&ret) == 0xbeef || V_I4(&ret) == 0 /* Win8 */, "expected 0xdead, got %ld\n", V_I4(&ret));

    hr = IWinHttpRequest_Invoke(request, DISPID_HTTPREQUEST_OPTION, &IID_NULL, 0, 0, &params, NULL, NULL, NULL);
    ok(hr == S_OK, "error %#lx\n", hr);

    hr = IWinHttpRequest_Invoke(request, DISPID_HTTPREQUEST_OPTION, &IID_IUnknown, 0, DISPATCH_PROPERTYGET, &params, NULL, NULL, NULL);
    ok(hr == DISP_E_UNKNOWNINTERFACE, "error %#lx\n", hr);

    params.cArgs = 2;
    hr = IWinHttpRequest_Invoke(request, DISPID_HTTPREQUEST_OPTION, &IID_NULL, 0, DISPATCH_PROPERTYGET, &params, NULL, NULL, NULL);
    todo_wine
    ok(hr == S_OK, "error %#lx\n", hr);

    params.cArgs = 0;
    hr = IWinHttpRequest_Invoke(request, DISPID_HTTPREQUEST_OPTION, &IID_NULL, 0, DISPATCH_PROPERTYGET, &params, NULL, NULL, NULL);
    ok(hr == DISP_E_PARAMNOTFOUND, "error %#lx\n", hr);

    SysFreeString(utf8);

    params.cArgs = 1;
    V_VT(&arg[0]) = VT_I4;
    V_I4(&arg[0]) = AutoLogonPolicy_Never;
    VariantInit(&ret);
    hr = IWinHttpRequest_Invoke(request, DISPID_HTTPREQUEST_SETAUTOLOGONPOLICY, &IID_NULL, 0,
                                DISPATCH_METHOD, &params, &ret, NULL, NULL);
    ok(hr == S_OK, "error %#lx\n", hr);

    IWinHttpRequest_Release(request);

    CoUninitialize();
}

static void test_WinHttpDetectAutoProxyConfigUrl(void)
{
    BOOL ret;
    WCHAR *url;
    DWORD error;

    SetLastError(0xdeadbeef);
    ret = WinHttpDetectAutoProxyConfigUrl( 0, NULL );
    error = GetLastError();
    ok( !ret, "expected failure\n" );
    ok( error == ERROR_INVALID_PARAMETER, "got %lu\n", error );

    url = NULL;
    SetLastError(0xdeadbeef);
    ret = WinHttpDetectAutoProxyConfigUrl( 0, &url );
    error = GetLastError();
    ok( !ret, "expected failure\n" );
    ok( error == ERROR_INVALID_PARAMETER, "got %lu\n", error );

    SetLastError(0xdeadbeef);
    ret = WinHttpDetectAutoProxyConfigUrl( WINHTTP_AUTO_DETECT_TYPE_DNS_A, NULL );
    error = GetLastError();
    ok( !ret, "expected failure\n" );
    ok( error == ERROR_INVALID_PARAMETER, "got %lu\n", error );

    url = (WCHAR *)0xdeadbeef;
    SetLastError(0xdeadbeef);
    ret = WinHttpDetectAutoProxyConfigUrl( WINHTTP_AUTO_DETECT_TYPE_DNS_A, &url );
    error = GetLastError();
    if (!ret)
    {
        ok( error == ERROR_WINHTTP_AUTODETECTION_FAILED, "got %lu\n", error );
        ok( !url || broken(url == (WCHAR *)0xdeadbeef), "got %p\n", url );
    }
    else
    {
        trace("%s\n", wine_dbgstr_w(url));
        GlobalFree( url );
    }

    url = (WCHAR *)0xdeadbeef;
    SetLastError(0xdeadbeef);
    ret = WinHttpDetectAutoProxyConfigUrl( WINHTTP_AUTO_DETECT_TYPE_DHCP, &url );
    error = GetLastError();
    if (!ret)
    {
        ok( error == ERROR_WINHTTP_AUTODETECTION_FAILED, "got %lu\n", error );
        ok( !url || broken(url == (WCHAR *)0xdeadbeef), "got %p\n", url );
    }
    else
    {
        ok( error == ERROR_SUCCESS, "got %lu\n", error );
        trace("%s\n", wine_dbgstr_w(url));
        GlobalFree( url );
    }
}

static void test_WinHttpGetIEProxyConfigForCurrentUser(void)
{
    BOOL ret;
    DWORD error;
    WINHTTP_CURRENT_USER_IE_PROXY_CONFIG cfg;

    memset( &cfg, 0, sizeof(cfg) );

    SetLastError(0xdeadbeef);
    ret = WinHttpGetIEProxyConfigForCurrentUser( NULL );
    error = GetLastError();
    ok( !ret, "expected failure\n" );
    ok( error == ERROR_INVALID_PARAMETER, "got %lu\n", error );

    SetLastError(0xdeadbeef);
    ret = WinHttpGetIEProxyConfigForCurrentUser( &cfg );
    error = GetLastError();
    ok( ret, "expected success\n" );
    ok( error == ERROR_SUCCESS, "got %lu\n", error );

    trace("IEProxy.AutoDetect=%d\n", cfg.fAutoDetect);
    trace("IEProxy.AutoConfigUrl=%s\n", wine_dbgstr_w(cfg.lpszAutoConfigUrl));
    trace("IEProxy.Proxy=%s\n", wine_dbgstr_w(cfg.lpszProxy));
    trace("IEProxy.ProxyBypass=%s\n", wine_dbgstr_w(cfg.lpszProxyBypass));
    GlobalFree( cfg.lpszAutoConfigUrl );
    GlobalFree( cfg.lpszProxy );
    GlobalFree( cfg.lpszProxyBypass );
}

static void test_WinHttpGetProxyForUrl(int port)
{
    WCHAR pac_url[64];
    BOOL ret, old_winhttp = FALSE;
    DWORD error;
    HINTERNET session;
    WINHTTP_AUTOPROXY_OPTIONS options;
    WINHTTP_PROXY_INFO info;

    memset( &options, 0, sizeof(options) );

    SetLastError(0xdeadbeef);
    ret = WinHttpGetProxyForUrl( NULL, NULL, NULL, NULL );
    error = GetLastError();
    ok( !ret, "expected failure\n" );
    ok( error == ERROR_INVALID_HANDLE, "got %lu\n", error );

    session = WinHttpOpen( L"winetest", 0, NULL, NULL, 0 );
    ok( session != NULL, "failed to open session %lu\n", GetLastError() );

    SetLastError(0xdeadbeef);
    ret = WinHttpGetProxyForUrl( session, NULL, NULL, NULL );
    error = GetLastError();
    ok( !ret, "expected failure\n" );
    ok( error == ERROR_INVALID_PARAMETER, "got %lu\n", error );

    SetLastError(0xdeadbeef);
    ret = WinHttpGetProxyForUrl( session, L"", NULL, NULL );
    error = GetLastError();
    ok( !ret, "expected failure\n" );
    ok( error == ERROR_INVALID_PARAMETER, "got %lu\n", error );

    SetLastError(0xdeadbeef);
    ret = WinHttpGetProxyForUrl( session, L"http://winehq.org", NULL, NULL );
    error = GetLastError();
    ok( !ret, "expected failure\n" );
    ok( error == ERROR_INVALID_PARAMETER, "got %lu\n", error );

    SetLastError(0xdeadbeef);
    ret = WinHttpGetProxyForUrl( session, L"http://winehq.org", &options, &info );
    error = GetLastError();
    ok( !ret, "expected failure\n" );
    ok( error == ERROR_INVALID_PARAMETER, "got %lu\n", error );

    options.dwFlags = WINHTTP_AUTOPROXY_AUTO_DETECT;
    options.dwAutoDetectFlags = WINHTTP_AUTO_DETECT_TYPE_DNS_A;

    SetLastError(0xdeadbeef);
    ret = WinHttpGetProxyForUrl( session, L"http://winehq.org", &options, NULL );
    error = GetLastError();
    ok( !ret, "expected failure\n" );
    ok( error == ERROR_INVALID_PARAMETER, "got %lu\n", error );

    options.dwFlags = WINHTTP_AUTOPROXY_AUTO_DETECT;
    options.dwAutoDetectFlags = 0;

    SetLastError(0xdeadbeef);
    ret = WinHttpGetProxyForUrl( session, L"http://winehq.org", &options, &info );
    error = GetLastError();
    ok( !ret, "expected failure\n" );
    ok( error == ERROR_INVALID_PARAMETER, "got %lu\n", error );

    options.dwFlags = WINHTTP_AUTOPROXY_AUTO_DETECT | WINHTTP_AUTOPROXY_CONFIG_URL;
    options.dwAutoDetectFlags = WINHTTP_AUTO_DETECT_TYPE_DNS_A;

    SetLastError(0xdeadbeef);
    ret = WinHttpGetProxyForUrl( session, L"http://winehq.org", &options, &info );
    error = GetLastError();
    ok( !ret, "expected failure\n" );
    ok( error == ERROR_INVALID_PARAMETER, "got %lu\n", error );

    options.dwFlags = WINHTTP_AUTOPROXY_AUTO_DETECT;
    options.dwAutoDetectFlags = WINHTTP_AUTO_DETECT_TYPE_DNS_A;

    memset( &info, 0, sizeof(info) );
    SetLastError(0xdeadbeef);
    ret = WinHttpGetProxyForUrl( session, L"http://winehq.org", &options, &info );
    error = GetLastError();
    if (ret)
    {
        ok( error == ERROR_SUCCESS, "got %lu\n", error );
        trace("Proxy.AccessType=%lu\n", info.dwAccessType);
        trace("Proxy.Proxy=%s\n", wine_dbgstr_w(info.lpszProxy));
        trace("Proxy.ProxyBypass=%s\n", wine_dbgstr_w(info.lpszProxyBypass));
        GlobalFree( info.lpszProxy );
        GlobalFree( info.lpszProxyBypass );

        ret = WinHttpGetProxyForUrl( session, L"http:", &options, &info );
        ok( !ret, "expected failure\n" );
    }

    options.dwFlags = WINHTTP_AUTOPROXY_CONFIG_URL;
    options.dwAutoDetectFlags = 0;
    options.lpszAutoConfigUrl = L"http://wpad/wpad.dat";

    memset( &info, 0, sizeof(info) );
    ret = WinHttpGetProxyForUrl( session, L"http://winehq.org", &options, &info );
    if (ret)
    {
        trace("Proxy.AccessType=%lu\n", info.dwAccessType);
        trace("Proxy.Proxy=%s\n", wine_dbgstr_w(info.lpszProxy));
        trace("Proxy.ProxyBypass=%s\n", wine_dbgstr_w(info.lpszProxyBypass));
        GlobalFree( info.lpszProxy );
        GlobalFree( info.lpszProxyBypass );
    }

    options.dwFlags = WINHTTP_AUTOPROXY_AUTO_DETECT|WINHTTP_AUTOPROXY_CONFIG_URL;
    options.dwAutoDetectFlags = WINHTTP_AUTO_DETECT_TYPE_DHCP|WINHTTP_AUTO_DETECT_TYPE_DNS_A;
    options.lpszAutoConfigUrl = L"http://wpad/wpad.dat";

    SetLastError(0xdeadbeef);
    memset( &info, 0, sizeof(info) );
    ret = WinHttpGetProxyForUrl( session, L"http://winehq.org", &options, &info );
    error = GetLastError();
    ok( error != ERROR_INVALID_PARAMETER, "got ERROR_INVALID_PARAMETER\n" );
    if (ret)
    {
        GlobalFree( info.lpszProxy );
        GlobalFree( info.lpszProxyBypass );
    }

    options.dwFlags = WINHTTP_AUTOPROXY_AUTO_DETECT;
    options.dwAutoDetectFlags = WINHTTP_AUTO_DETECT_TYPE_DHCP|WINHTTP_AUTO_DETECT_TYPE_DNS_A;

    ret = WinHttpGetProxyForUrl( session, L"http:", &options, &info );
    ok( !ret, "expected failure\n" );

    swprintf(pac_url, ARRAY_SIZE(pac_url), L"http://localhost:%d/proxy.pac?ver=1", port);
    options.dwFlags = WINHTTP_AUTOPROXY_CONFIG_URL | WINHTTP_AUTOPROXY_NO_CACHE_SVC;
    options.dwAutoDetectFlags = 0;
    options.lpszAutoConfigUrl = pac_url;

    ret = WinHttpGetProxyForUrl( session, L"HTTP://WINEHQ.ORG/Test.html", &options, &info);
    if (!ret)
    {
        old_winhttp = TRUE;
        options.dwFlags &= ~WINHTTP_AUTOPROXY_NO_CACHE_SVC;
        ret = WinHttpGetProxyForUrl( session, L"HTTP://WINEHQ.ORG/Test.html", &options, &info);
    }
    ok(ret, "expected success\n" );
    ok(info.dwAccessType == WINHTTP_ACCESS_TYPE_NAMED_PROXY,
            "info.dwAccessType = %lu\n", info.dwAccessType);
    ok(!wcscmp(info.lpszProxy, L"http___WINEHQ.ORG_Test.html_WINEHQ.ORG:8080") ||
            broken(old_winhttp && !wcscmp(info.lpszProxy, L"HTTP___WINEHQ.ORG_Test.html_WINEHQ.ORG:8080")),
            "info.Proxy = %s\n", wine_dbgstr_w(info.lpszProxy));
    ok(!info.lpszProxyBypass, "info.ProxyBypass = %s\n",
            wine_dbgstr_w(info.lpszProxyBypass));
    GlobalFree( info.lpszProxy );

    options.dwFlags |= WINHTTP_AUTOPROXY_HOST_LOWERCASE;

    ret = WinHttpGetProxyForUrl( session, L"HTTP://WINEHQ.ORG/Test.html", &options, &info);
    ok(ret, "expected success\n" );
    ok(info.dwAccessType == WINHTTP_ACCESS_TYPE_NAMED_PROXY,
            "info.dwAccessType = %lu\n", info.dwAccessType);
    ok(!wcscmp(info.lpszProxy, L"http___winehq.org_Test.html_winehq.org:8080") ||
            broken(old_winhttp && !wcscmp(info.lpszProxy, L"HTTP___winehq.org_Test.html_winehq.org:8080")),
            "info.Proxy = %s\n", wine_dbgstr_w(info.lpszProxy));
    ok(!info.lpszProxyBypass, "info.ProxyBypass = %s\n",
            wine_dbgstr_w(info.lpszProxyBypass));
    GlobalFree( info.lpszProxy );

    if (!old_winhttp)
    {
        options.dwFlags |= WINHTTP_AUTOPROXY_HOST_KEEPCASE;

        ret = WinHttpGetProxyForUrl( session, L"HTTP://WINEHQ.ORG/Test.html", &options, &info);
        ok(ret, "expected success\n" );
        ok(info.dwAccessType == WINHTTP_ACCESS_TYPE_NAMED_PROXY,
                "info.dwAccessType = %lu\n", info.dwAccessType);
        ok(!wcscmp(info.lpszProxy, L"http___WINEHQ.ORG_Test.html_WINEHQ.ORG:8080"),
                "info.Proxy = %s\n", wine_dbgstr_w(info.lpszProxy));
        ok(!info.lpszProxyBypass, "info.ProxyBypass = %s\n",
                wine_dbgstr_w(info.lpszProxyBypass));
        GlobalFree( info.lpszProxy );
    }

    memset( &info, 0, sizeof(info) );
    options.dwFlags = WINHTTP_AUTOPROXY_ALLOW_STATIC|WINHTTP_AUTOPROXY_AUTO_DETECT;
    options.dwAutoDetectFlags = WINHTTP_AUTO_DETECT_TYPE_DHCP|WINHTTP_AUTO_DETECT_TYPE_DNS_A;
    ret = WinHttpGetProxyForUrl( session, L"http://winehq.com/", &options, &info);
    ok(ret || broken(GetLastError() == ERROR_INVALID_PARAMETER) /* <= Win10 1607 */, "expected success\n" );
    if (!ret)
    {
        win_skip("WINHTTP_AUTOPROXY_ALLOW_STATIC not supported\n");
        WinHttpCloseHandle( session );
        return;
    }
    ok(info.dwAccessType == WINHTTP_ACCESS_TYPE_NO_PROXY,
            "info.dwAccessType = %lu\n", info.dwAccessType);
    ok(!info.lpszProxy, "info.Proxy = %s\n", wine_dbgstr_w(info.lpszProxy));
    ok(!info.lpszProxyBypass, "info.ProxyBypass = %s\n",
            wine_dbgstr_w(info.lpszProxyBypass));

    WinHttpCloseHandle( session );
}

static void test_chunked_read(void)
{
    WCHAR header[32];
    DWORD len, err, bytes_read;
    HINTERNET ses, con = NULL, req = NULL;
    char *buf;
    BOOL ret;

    trace( "starting chunked read test\n" );

    ses = WinHttpOpen( L"winetest", 0, NULL, NULL, 0 );
    ok( ses != NULL, "WinHttpOpen failed with error %lu\n", GetLastError() );
    if (!ses) goto done;

    con = WinHttpConnect( ses, L"test.winehq.org", 0, 0 );
    ok( con != NULL, "WinHttpConnect failed with error %lu\n", GetLastError() );
    if (!con) goto done;

    req = WinHttpOpenRequest( con, NULL, L"/tests/chunked", NULL, NULL, NULL, 0 );
    ok( req != NULL, "WinHttpOpenRequest failed with error %lu\n", GetLastError() );
    if (!req) goto done;

    ret = WinHttpSendRequest( req, NULL, 0, NULL, 0, 0, 0 );
    err = GetLastError();
    if (!ret && (err == ERROR_WINHTTP_CANNOT_CONNECT || err == ERROR_WINHTTP_TIMEOUT))
    {
        skip("connection failed, skipping\n");
        goto done;
    }
    ok( ret, "WinHttpSendRequest failed with error %lu\n", GetLastError() );
    if (!ret) goto done;

    ret = WinHttpReceiveResponse( req, NULL );
    ok( ret, "WinHttpReceiveResponse failed with error %lu\n", GetLastError() );
    if (!ret) goto done;

    header[0] = 0;
    len = sizeof(header);
    ret = WinHttpQueryHeaders( req, WINHTTP_QUERY_TRANSFER_ENCODING, NULL, header, &len, 0 );
    ok( ret, "failed to get TRANSFER_ENCODING header with error %lu\n", GetLastError() );
    ok( !lstrcmpW( header, L"chunked" ), "wrong transfer encoding %s\n", wine_dbgstr_w(header) );
    trace( "transfer encoding: %s\n", wine_dbgstr_w(header) );

    header[0] = 0;
    len = sizeof(header);
    SetLastError( 0xdeadbeef );
    ret = WinHttpQueryHeaders( req, WINHTTP_QUERY_CONTENT_LENGTH, NULL, &header, &len, 0 );
    ok( !ret, "unexpected CONTENT_LENGTH header %s\n", wine_dbgstr_w(header) );
    ok( GetLastError() == ERROR_WINHTTP_HEADER_NOT_FOUND, "wrong error %lu\n", GetLastError() );

    len = 0xdeadbeef;
    ret = WinHttpQueryDataAvailable( req, &len );
    ok( ret, "got %lu\n", GetLastError() );
    ok( len == 70, "got %lu\n", len );

    buf = HeapAlloc( GetProcessHeap(), 0, len + 1 );
    ret = WinHttpReadData( req, buf, len, &bytes_read );
    ok(ret, "got %lu\n", GetLastError());
    buf[bytes_read] = 0;
    ok( len == bytes_read, "only got %lu of %lu available\n", bytes_read, len );
    ok( buf[bytes_read - 1] == '\n', "received partial line '%s'\n", buf );
    HeapFree( GetProcessHeap(), 0, buf );

    len = 0xdeadbeef;
    ret = WinHttpQueryDataAvailable( req, &len );
    ok( ret, "got %lu\n", GetLastError() );
    ok( len == 5, "got %lu\n", len );

    buf = HeapAlloc( GetProcessHeap(), 0, len + 1 );
    ret = WinHttpReadData( req, buf, len, &bytes_read );
    ok(ret, "got %lu\n", GetLastError());
    buf[bytes_read] = 0;
    ok( len == bytes_read, "only got %lu of %lu available\n", bytes_read, len );
    ok( buf[bytes_read - 1] == '\n', "received partial line '%s'\n", buf );
    HeapFree( GetProcessHeap(), 0, buf );

done:
    if (req) WinHttpCloseHandle( req );
    if (con) WinHttpCloseHandle( con );
    if (ses) WinHttpCloseHandle( ses );
}

static void test_max_http_automatic_redirects (void)
{
    HINTERNET session, request, connection;
    DWORD max_redirects, err, size;
    WCHAR url[128];
    BOOL ret;

    session = WinHttpOpen(L"winetest", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    ok(session != NULL, "WinHttpOpen failed to open session.\n");

    connection = WinHttpConnect (session, L"test.winehq.org", INTERNET_DEFAULT_HTTP_PORT, 0);
    ok(connection != NULL, "WinHttpConnect failed to open a connection, error: %lu\n", GetLastError());

    /* Test with 2 redirects (page will try to redirect 3 times) */
    request = WinHttpOpenRequest(connection, L"GET", L"tests/redirecttest.php?max=3", NULL, WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_BYPASS_PROXY_CACHE);
    if (request == NULL && GetLastError() == ERROR_WINHTTP_NAME_NOT_RESOLVED)
    {
        skip("Network unreachable, skipping.\n");
        goto done;
    }
    ok(request != NULL, "WinHttpOpenRequest failed to open a request, error: %lu\n", GetLastError());
    if (!request) goto done;

    max_redirects = 2;
    ret = WinHttpSetOption(request, WINHTTP_OPTION_MAX_HTTP_AUTOMATIC_REDIRECTS, &max_redirects, sizeof(max_redirects));
    ok(ret, "WinHttpSetOption failed: %lu\n", GetLastError());

    ret = WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
    err = GetLastError();
    if (!ret && (err == ERROR_WINHTTP_CANNOT_CONNECT || err == ERROR_WINHTTP_TIMEOUT))
    {
        skip("connection failed, skipping\n");
        goto done;
    }
    ok(ret == TRUE, "WinHttpSendRequest failed: %lu\n", GetLastError());

    url[0] = 0;
    size = sizeof(url);
    ret = WinHttpQueryOption(request, WINHTTP_OPTION_URL, url, &size);
    ok(ret, "got %lu\n", GetLastError());
    ok(!wcscmp(url, L"http://test.winehq.org/tests/redirecttest.php?max=3"), "got %s\n", wine_dbgstr_w(url));

    SetLastError(0xdeadbeef);
    ret = WinHttpReceiveResponse(request, NULL);
    ok(!ret, "WinHttpReceiveResponse succeeded, expected failure\n");
    ok(GetLastError() == ERROR_WINHTTP_REDIRECT_FAILED, "Expected ERROR_WINHTTP_REDIRECT_FAILED, got %lu\n", GetLastError());

    url[0] = 0;
    size = sizeof(url);
    ret = WinHttpQueryOption(request, WINHTTP_OPTION_URL, url, &size);
    ok(ret, "got %lu\n", GetLastError());
    ok(!wcscmp(url, L"http://test.winehq.org/tests/redirecttest.php?id=2&max=3") ||
       broken(!wcscmp(url, L"http://test.winehq.org/tests/redirecttest.php?id=1&max=3")) /* < Win10 1809 */,
       "got %s\n", wine_dbgstr_w(url));

 done:
    ret = WinHttpCloseHandle(request);
    ok(ret == TRUE, "WinHttpCloseHandle failed on closing request, got %d.\n", ret);
    ret = WinHttpCloseHandle(connection);
    ok(ret == TRUE, "WinHttpCloseHandle failed on closing connection, got %d.\n", ret);
    ret = WinHttpCloseHandle(session);
    ok(ret == TRUE, "WinHttpCloseHandle failed on closing session, got %d.\n", ret);
}

static const BYTE pfxdata[] =
{
    0x30, 0x82, 0x0b, 0x1d, 0x02, 0x01, 0x03, 0x30, 0x82, 0x0a, 0xe3, 0x06,
    0x09, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x07, 0x01, 0xa0, 0x82,
    0x0a, 0xd4, 0x04, 0x82, 0x0a, 0xd0, 0x30, 0x82, 0x0a, 0xcc, 0x30, 0x82,
    0x05, 0x07, 0x06, 0x09, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x07,
    0x06, 0xa0, 0x82, 0x04, 0xf8, 0x30, 0x82, 0x04, 0xf4, 0x02, 0x01, 0x00,
    0x30, 0x82, 0x04, 0xed, 0x06, 0x09, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d,
    0x01, 0x07, 0x01, 0x30, 0x1c, 0x06, 0x0a, 0x2a, 0x86, 0x48, 0x86, 0xf7,
    0x0d, 0x01, 0x0c, 0x01, 0x06, 0x30, 0x0e, 0x04, 0x08, 0xac, 0x3e, 0x35,
    0xa8, 0xed, 0x0d, 0x50, 0x07, 0x02, 0x02, 0x08, 0x00, 0x80, 0x82, 0x04,
    0xc0, 0x5a, 0x62, 0x55, 0x25, 0xf6, 0x2c, 0xf1, 0x78, 0x6c, 0x63, 0x96,
    0x8a, 0xea, 0x04, 0x64, 0xb3, 0x99, 0x3b, 0x80, 0x50, 0x05, 0x37, 0x55,
    0xa3, 0x5e, 0x9f, 0x35, 0xc3, 0x3c, 0xdc, 0xf6, 0xc4, 0xc1, 0x39, 0xa2,
    0xd7, 0x50, 0xad, 0xf9, 0x29, 0x3c, 0x51, 0xea, 0x15, 0x20, 0x25, 0xd3,
    0x4d, 0x69, 0xdf, 0x10, 0xd8, 0x9d, 0x60, 0x78, 0x8a, 0x70, 0x44, 0x7f,
    0x01, 0x4f, 0x4a, 0xfa, 0xab, 0xfd, 0x46, 0x48, 0x96, 0x2b, 0x69, 0xfc,
    0x11, 0xf8, 0x3f, 0xd3, 0x79, 0x09, 0x75, 0x81, 0x47, 0xdf, 0xce, 0xfe,
    0x07, 0x2f, 0x0a, 0xd8, 0xac, 0x87, 0x14, 0x1f, 0x7b, 0x95, 0x70, 0xee,
    0x7e, 0x52, 0x90, 0x11, 0xd6, 0x69, 0xf4, 0xd5, 0x38, 0x85, 0xc9, 0xc1,
    0x07, 0x01, 0xe8, 0xbb, 0xfb, 0xe2, 0x08, 0xa8, 0xfa, 0xbf, 0xf0, 0x92,
    0x63, 0x1d, 0xbb, 0x2b, 0x45, 0x6f, 0xce, 0x97, 0x01, 0xd7, 0x95, 0xf0,
    0x9c, 0x9a, 0x6b, 0x73, 0x01, 0xbf, 0xf9, 0x3d, 0xc8, 0x2b, 0x86, 0x7a,
    0xd5, 0x65, 0x84, 0xd7, 0xff, 0xb2, 0xf9, 0x20, 0x52, 0x35, 0xc5, 0x60,
    0x33, 0x70, 0x1d, 0x2f, 0x26, 0x09, 0x1c, 0x22, 0x17, 0xd8, 0x08, 0x4e,
    0x69, 0x20, 0xe2, 0x71, 0xe4, 0x07, 0xb1, 0x48, 0x5f, 0x20, 0x08, 0x7a,
    0xbf, 0x65, 0x53, 0x23, 0x07, 0xf9, 0x6c, 0xde, 0x3e, 0x29, 0xbf, 0x6b,
    0xef, 0xbb, 0x6a, 0x5f, 0x79, 0xa1, 0x72, 0xa1, 0x10, 0x24, 0x80, 0xb4,
    0x44, 0xb8, 0xc9, 0xfc, 0xa3, 0x36, 0x7e, 0x23, 0x37, 0x58, 0xc6, 0x1e,
    0xe8, 0x42, 0x4d, 0xb5, 0xf5, 0x58, 0x93, 0x21, 0x38, 0xa2, 0xc4, 0xa9,
    0x01, 0x96, 0xf9, 0x61, 0xac, 0x55, 0xb3, 0x3d, 0xe4, 0x54, 0x8b, 0x6c,
    0xc3, 0x83, 0xff, 0x50, 0x87, 0x94, 0xe8, 0x35, 0x3c, 0x26, 0x0d, 0x20,
    0x8a, 0x25, 0x0e, 0xb6, 0x67, 0x78, 0x29, 0xc7, 0xbf, 0x76, 0x8e, 0x62,
    0x62, 0xc4, 0x50, 0xd6, 0xc5, 0x3c, 0xb4, 0x7a, 0x35, 0xbe, 0x53, 0x52,
    0xc4, 0xe4, 0x10, 0xb3, 0xe0, 0x73, 0xb0, 0xd1, 0xc1, 0x5a, 0x4f, 0x4e,
    0x64, 0x0d, 0x92, 0x51, 0x2d, 0x4d, 0xec, 0xb0, 0xc6, 0x40, 0x1b, 0x03,
    0x89, 0x7f, 0xc2, 0x2c, 0xe3, 0x2c, 0xbd, 0x8c, 0x9c, 0xd9, 0xe0, 0x08,
    0x59, 0xd3, 0xaf, 0x48, 0x56, 0x89, 0x60, 0x85, 0x76, 0xe0, 0xd8, 0x7c,
    0xcf, 0x02, 0x8f, 0xfd, 0xb2, 0x8f, 0x2b, 0x61, 0xcf, 0x28, 0x56, 0x8b,
    0x6b, 0x03, 0x2b, 0x2f, 0x83, 0x31, 0xa0, 0x1c, 0xd1, 0x6c, 0x87, 0x49,
    0xc4, 0x77, 0x55, 0x1f, 0x61, 0x45, 0x58, 0x88, 0x9f, 0x01, 0xc3, 0x63,
    0x62, 0x30, 0x35, 0xdf, 0x61, 0x74, 0x55, 0x63, 0x3f, 0xae, 0x41, 0xc1,
    0xb8, 0xf0, 0x9f, 0xab, 0x25, 0xad, 0x41, 0x5c, 0x1f, 0x00, 0x0d, 0xef,
    0xf0, 0xcf, 0xaf, 0x41, 0x23, 0xca, 0x8c, 0x38, 0xea, 0x5a, 0xe4, 0x8b,
    0xb4, 0x89, 0xd0, 0x76, 0x7f, 0x2b, 0x77, 0x8f, 0xe4, 0x44, 0xd5, 0x37,
    0xac, 0xc2, 0x09, 0x7e, 0x7e, 0x7e, 0x02, 0x5c, 0x27, 0x01, 0xcb, 0x4d,
    0xea, 0xb3, 0x97, 0x36, 0x35, 0xd2, 0x05, 0x3c, 0x4e, 0xb8, 0x04, 0x5c,
    0xb8, 0x95, 0x3f, 0xc6, 0xbf, 0xd4, 0x20, 0x01, 0xfb, 0xed, 0x37, 0x5a,
    0xad, 0x4c, 0x61, 0x93, 0xfe, 0x95, 0x7c, 0x34, 0x11, 0x15, 0x9d, 0x00,
    0x0b, 0x99, 0x69, 0xcb, 0x7e, 0xb9, 0x53, 0x46, 0x57, 0x39, 0x3f, 0x59,
    0x4b, 0x30, 0x8d, 0xfb, 0x84, 0x66, 0x2d, 0x06, 0xc9, 0x88, 0xa6, 0x18,
    0xd7, 0x36, 0xc6, 0xf6, 0xf7, 0x47, 0x85, 0x38, 0xc8, 0x3d, 0x37, 0xea,
    0x57, 0x4c, 0xb0, 0x7c, 0x95, 0x29, 0x84, 0xab, 0xbb, 0x19, 0x86, 0xc2,
    0xc5, 0x99, 0x01, 0x38, 0x6b, 0xf1, 0xd3, 0x1d, 0xa8, 0x02, 0xf9, 0x6f,
    0xaa, 0xf1, 0x57, 0xd0, 0x88, 0x68, 0x62, 0x5f, 0x9f, 0x7a, 0x63, 0xba,
    0x3a, 0xc9, 0x95, 0x11, 0x3c, 0xf9, 0xa1, 0xc1, 0x35, 0xfe, 0xd5, 0x12,
    0x49, 0x88, 0x0d, 0x5c, 0xe2, 0xd1, 0x15, 0x18, 0xfb, 0xd5, 0x7f, 0x19,
    0x3f, 0xaf, 0xa0, 0xcb, 0x31, 0x20, 0x9e, 0x03, 0x93, 0xa4, 0x66, 0xbd,
    0x83, 0xe8, 0x60, 0x34, 0x55, 0x0d, 0x97, 0x10, 0x23, 0x24, 0x7a, 0x45,
    0x36, 0xb4, 0xc4, 0xee, 0x60, 0x6f, 0xd8, 0x46, 0xc5, 0xac, 0x2b, 0xa9,
    0x18, 0x74, 0x83, 0x1e, 0xdf, 0x7c, 0x1a, 0x5a, 0xe8, 0x5f, 0x8b, 0x4f,
    0x9f, 0x40, 0x3e, 0x5e, 0xfb, 0xd3, 0x68, 0xac, 0x34, 0x62, 0x30, 0x23,
    0xb6, 0xbc, 0xdf, 0xbc, 0xc7, 0x25, 0xd2, 0x1b, 0x57, 0x33, 0xfb, 0x78,
    0x22, 0x21, 0x1e, 0x3a, 0xf6, 0x44, 0x18, 0x7e, 0x12, 0x36, 0x47, 0x58,
    0xd0, 0x59, 0x26, 0x98, 0x98, 0x95, 0xf4, 0xd1, 0xaa, 0x45, 0xaa, 0xe7,
    0xd1, 0xe6, 0x2d, 0x78, 0xf0, 0x8b, 0x1c, 0xfd, 0xf8, 0x50, 0x60, 0xa2,
    0x1e, 0x7f, 0xe3, 0x31, 0x77, 0x31, 0x58, 0x99, 0x0f, 0xda, 0x0e, 0xa3,
    0xc6, 0x7a, 0x30, 0x45, 0x55, 0x11, 0x91, 0x77, 0x41, 0x79, 0xd3, 0x56,
    0xb2, 0x07, 0x00, 0x61, 0xab, 0xec, 0x27, 0xc7, 0x9f, 0xfa, 0x89, 0x08,
    0xc2, 0x87, 0xcf, 0xe9, 0xdc, 0x9e, 0x29, 0x22, 0xfb, 0x23, 0x7f, 0x9d,
    0x89, 0xd5, 0x6e, 0x75, 0x20, 0xd8, 0x00, 0x5b, 0xc4, 0x94, 0xbb, 0xc5,
    0xb2, 0xba, 0x77, 0x2b, 0xf6, 0x3c, 0x88, 0xb0, 0x4c, 0x38, 0x46, 0x55,
    0xee, 0x8b, 0x03, 0x15, 0xbc, 0x0a, 0x1d, 0x47, 0x87, 0x44, 0xaf, 0xb1,
    0x2a, 0xa7, 0x4d, 0x08, 0xdf, 0x3b, 0x2d, 0x70, 0xa1, 0x67, 0x31, 0x76,
    0x6e, 0x6f, 0x40, 0x3b, 0x3b, 0xe8, 0xf9, 0xdf, 0x90, 0xa4, 0xce, 0x7f,
    0xb8, 0x2d, 0x69, 0xcb, 0x1c, 0x1e, 0x94, 0xcd, 0xb1, 0xd8, 0x43, 0x22,
    0xb8, 0x4f, 0x98, 0x92, 0x74, 0xb3, 0xde, 0xeb, 0x7a, 0xcb, 0xfa, 0xd0,
    0x36, 0xe4, 0x5d, 0xfa, 0xd3, 0xce, 0xf9, 0xba, 0x3e, 0x0f, 0x6c, 0xc3,
    0x5b, 0xb3, 0x81, 0x84, 0x6e, 0x5d, 0xc1, 0x21, 0x89, 0xec, 0x67, 0x9a,
    0xfd, 0x55, 0x20, 0xb0, 0x71, 0x53, 0xae, 0xf8, 0xa4, 0x8d, 0xd5, 0xe5,
    0x2d, 0x3a, 0xce, 0x89, 0x55, 0x8c, 0x4f, 0x3b, 0x37, 0x95, 0x4e, 0x15,
    0xbe, 0xe7, 0xd1, 0x7a, 0x36, 0x82, 0x45, 0x69, 0x7c, 0x27, 0x4f, 0xb9,
    0x4b, 0x7d, 0xcd, 0x59, 0xc8, 0xf4, 0x8b, 0x0f, 0x4f, 0x75, 0x23, 0xd3,
    0xd0, 0xc7, 0x10, 0x79, 0xc0, 0xf1, 0xac, 0x14, 0xf7, 0x0d, 0xc8, 0x5e,
    0xfc, 0xff, 0x1a, 0x2b, 0x10, 0x88, 0x7e, 0x7e, 0x2f, 0xfa, 0x7b, 0x9f,
    0x47, 0x23, 0x34, 0xfc, 0xf5, 0xde, 0xd9, 0xa3, 0x05, 0x99, 0x2a, 0x96,
    0x83, 0x3d, 0xa4, 0x7f, 0x6a, 0x66, 0x9b, 0xe7, 0xf1, 0x00, 0x4e, 0x9a,
    0xfc, 0x68, 0xd2, 0x74, 0x17, 0xba, 0xc9, 0xc8, 0x20, 0x39, 0xa1, 0xa8,
    0x85, 0xc6, 0x10, 0x2b, 0xab, 0x97, 0x34, 0x2d, 0x49, 0x68, 0x57, 0xb0,
    0x43, 0xee, 0x25, 0xbb, 0x35, 0x1b, 0x03, 0x99, 0xa3, 0x21, 0x68, 0x66,
    0x86, 0x3f, 0xc6, 0xfc, 0x49, 0xf0, 0xba, 0x5f, 0x00, 0xc6, 0xe3, 0x1c,
    0xb2, 0x9f, 0x16, 0x7f, 0xc7, 0x40, 0x4a, 0x9a, 0x39, 0xc1, 0x95, 0x69,
    0xa2, 0x87, 0xba, 0x58, 0xc6, 0xf2, 0xd6, 0x66, 0xa6, 0x4c, 0x6d, 0x29,
    0x9c, 0xa8, 0x6e, 0xa9, 0xd2, 0xe4, 0x54, 0x17, 0x89, 0xe2, 0x43, 0xf0,
    0xe1, 0x8b, 0x57, 0x84, 0x6c, 0x87, 0x63, 0x17, 0xbb, 0xf6, 0x33, 0x1b,
    0xe4, 0x34, 0x6a, 0x80, 0x70, 0x7b, 0x1b, 0xfd, 0xf8, 0x79, 0x28, 0xc8,
    0x3c, 0x8e, 0xa4, 0xd5, 0xb8, 0x96, 0x54, 0xd4, 0xec, 0x72, 0xe5, 0x40,
    0x8f, 0x56, 0xde, 0x82, 0x15, 0x72, 0x4d, 0xd8, 0x0c, 0x07, 0xea, 0xe6,
    0x44, 0xcd, 0x94, 0x73, 0x5c, 0x04, 0xe8, 0x8e, 0xb7, 0xc7, 0xc9, 0x29,
    0xdc, 0x04, 0xef, 0x7c, 0x31, 0x9b, 0x50, 0xbc, 0xea, 0x71, 0x1f, 0x28,
    0x22, 0xb6, 0x04, 0x53, 0x2e, 0x71, 0xc4, 0xf6, 0xbb, 0x88, 0x51, 0xee,
    0x3e, 0x76, 0x65, 0xb4, 0x4b, 0x1b, 0xa3, 0xec, 0x7b, 0xa7, 0x9d, 0x31,
    0x5d, 0xb8, 0x9f, 0xab, 0x6b, 0x54, 0x7d, 0xbd, 0xc1, 0x2c, 0x55, 0xb0,
    0x23, 0x8c, 0x06, 0x60, 0x01, 0x4f, 0x60, 0x85, 0x56, 0x7f, 0xfb, 0x99,
    0x0c, 0xdc, 0x8c, 0x09, 0x37, 0x46, 0x5b, 0x97, 0x5d, 0xe8, 0x31, 0x00,
    0x1b, 0x30, 0x9b, 0x02, 0x92, 0x29, 0xb5, 0x20, 0xce, 0x4b, 0x90, 0xfb,
    0x91, 0x07, 0x5a, 0xd3, 0xf5, 0xa0, 0xe6, 0x8f, 0xf8, 0x73, 0xc5, 0x4b,
    0xbb, 0xad, 0x2a, 0xeb, 0xa8, 0xb7, 0x68, 0x34, 0x36, 0x47, 0xd5, 0x4b,
    0x61, 0x89, 0x53, 0xe6, 0xb6, 0xb1, 0x07, 0xe4, 0x08, 0x2e, 0xed, 0x50,
    0xd4, 0x1e, 0xed, 0x7f, 0xbf, 0x35, 0x68, 0x04, 0x45, 0x72, 0x86, 0x71,
    0x15, 0x55, 0xdf, 0xe6, 0x30, 0xc0, 0x8b, 0x8a, 0xb0, 0x6c, 0xd0, 0x35,
    0x57, 0x8f, 0x04, 0x37, 0xbc, 0xe1, 0xb8, 0xbf, 0x27, 0x37, 0x3d, 0xd0,
    0xc8, 0x46, 0x67, 0x42, 0x51, 0x30, 0x82, 0x05, 0xbd, 0x06, 0x09, 0x2a,
    0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x07, 0x01, 0xa0, 0x82, 0x05, 0xae,
    0x04, 0x82, 0x05, 0xaa, 0x30, 0x82, 0x05, 0xa6, 0x30, 0x82, 0x05, 0xa2,
    0x06, 0x0b, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x0c, 0x0a, 0x01,
    0x02, 0xa0, 0x82, 0x04, 0xee, 0x30, 0x82, 0x04, 0xea, 0x30, 0x1c, 0x06,
    0x0a, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x0c, 0x01, 0x03, 0x30,
    0x0e, 0x04, 0x08, 0x9f, 0xa4, 0x72, 0x2b, 0x6b, 0x0e, 0xcb, 0x9f, 0x02,
    0x02, 0x08, 0x00, 0x04, 0x82, 0x04, 0xc8, 0xe5, 0x35, 0xb9, 0x72, 0x28,
    0x20, 0x28, 0xad, 0xe3, 0x01, 0xd7, 0x0b, 0xe0, 0x4e, 0x36, 0xc3, 0x73,
    0x06, 0xd5, 0xf6, 0x75, 0x1a, 0x78, 0xb2, 0xd8, 0xf6, 0x5a, 0x85, 0x8e,
    0x50, 0xa3, 0x05, 0x49, 0x02, 0x2d, 0xf8, 0xa3, 0x2f, 0xe6, 0x02, 0x7a,
    0xd5, 0x0b, 0x1d, 0xf1, 0xd1, 0xe4, 0x16, 0xaa, 0x70, 0x2e, 0x34, 0xdb,
    0x56, 0xd9, 0x33, 0x94, 0x11, 0xaa, 0x60, 0xd4, 0xfa, 0x5b, 0xd1, 0xb3,
    0x2e, 0x86, 0x6a, 0x5a, 0x69, 0xdf, 0x11, 0x91, 0xb0, 0xca, 0x82, 0xff,
    0x63, 0xad, 0x6a, 0x0b, 0x90, 0xa6, 0xc7, 0x9b, 0xef, 0x9a, 0xf8, 0x96,
    0xec, 0xe4, 0xc4, 0xdf, 0x55, 0x4c, 0x12, 0x07, 0xab, 0x7c, 0x5c, 0x68,
    0x47, 0xf2, 0x92, 0xfb, 0x94, 0xab, 0xc3, 0x64, 0xd3, 0xfe, 0xb2, 0x16,
    0xb4, 0x78, 0x80, 0x52, 0xe9, 0x32, 0x39, 0x3b, 0x8d, 0x12, 0x91, 0x36,
    0xfd, 0xa1, 0x97, 0xc2, 0x0a, 0x4a, 0xf1, 0xb3, 0x8a, 0xe4, 0x01, 0xed,
    0x0a, 0xda, 0x2e, 0xa0, 0x38, 0xa9, 0x47, 0x3d, 0x3a, 0x64, 0x87, 0x06,
    0xc3, 0x83, 0x60, 0xaf, 0x84, 0xdb, 0x87, 0xff, 0x70, 0x61, 0x43, 0x7d,
    0x2d, 0x61, 0x9a, 0xf7, 0x0d, 0xca, 0x0c, 0x0f, 0xbe, 0x43, 0x5b, 0x99,
    0xe1, 0x90, 0x64, 0x1f, 0xa7, 0x1b, 0xa6, 0xa6, 0x5c, 0x13, 0x70, 0xa3,
    0xdb, 0xd7, 0xf0, 0xe8, 0x7a, 0xb0, 0xd1, 0x9b, 0x52, 0xa6, 0x4f, 0xd6,
    0xff, 0x54, 0x4d, 0xa6, 0x15, 0x05, 0x5c, 0xe9, 0x04, 0x6a, 0xc3, 0x49,
    0x12, 0x2f, 0x24, 0x03, 0xc3, 0x80, 0x06, 0xa6, 0x07, 0x8b, 0x96, 0xe7,
    0x39, 0x31, 0x6d, 0xd3, 0x1b, 0xa5, 0x45, 0x58, 0x04, 0xe7, 0x87, 0xdf,
    0x26, 0xfb, 0x1b, 0x9f, 0x92, 0x93, 0x32, 0x12, 0x9a, 0xc9, 0xe6, 0xcb,
    0x88, 0x14, 0x9f, 0x23, 0x0b, 0x52, 0xa2, 0xb8, 0x32, 0x6c, 0xa9, 0x33,
    0xa1, 0x17, 0xe8, 0x4a, 0xd4, 0x5c, 0x7d, 0xb3, 0xa3, 0x64, 0x86, 0x03,
    0x7c, 0x7c, 0x3f, 0x99, 0xdc, 0x21, 0x9f, 0x93, 0xc6, 0xb9, 0x1d, 0xe0,
    0x21, 0x79, 0x78, 0x35, 0xdc, 0x1e, 0x27, 0x3c, 0x73, 0x7f, 0x0f, 0xd6,
    0x4f, 0xde, 0xe9, 0xb4, 0xb7, 0xe3, 0xf5, 0x72, 0xce, 0x42, 0xf3, 0x91,
    0x5b, 0x84, 0xba, 0xbb, 0xae, 0xf0, 0x87, 0x0f, 0x50, 0xa4, 0x5e, 0x80,
    0x23, 0x57, 0x2b, 0xa0, 0xa3, 0xc3, 0x8a, 0x2f, 0xa8, 0x7a, 0x1a, 0x65,
    0x8f, 0x62, 0xf8, 0x3e, 0xe2, 0xcd, 0xbc, 0x63, 0x56, 0x8e, 0x77, 0xf3,
    0xf9, 0x69, 0x10, 0x57, 0xa8, 0xaf, 0x67, 0x2a, 0x9f, 0x7f, 0x7e, 0xeb,
    0x1d, 0x99, 0xa6, 0x67, 0xcd, 0x9e, 0x42, 0x2e, 0x5e, 0x4e, 0x61, 0x24,
    0xfa, 0xca, 0x2a, 0xeb, 0x62, 0x1f, 0xa3, 0x14, 0x0a, 0x06, 0x4b, 0x77,
    0x78, 0x77, 0x9b, 0xf1, 0x03, 0xcc, 0xb5, 0xfe, 0xfb, 0x7a, 0x77, 0xa6,
    0x82, 0x9f, 0xe5, 0xde, 0x9d, 0x0d, 0x4d, 0x37, 0xc6, 0x12, 0x73, 0x6d,
    0xea, 0xbb, 0x48, 0xf0, 0xd2, 0x81, 0xcc, 0x1a, 0x47, 0xfa, 0xa4, 0xd2,
    0xb2, 0x27, 0xa0, 0xfc, 0x30, 0x04, 0xdb, 0x05, 0xd3, 0x0b, 0xbc, 0x4d,
    0x7a, 0x99, 0xef, 0x7f, 0x26, 0x01, 0xd4, 0x07, 0x0b, 0x1e, 0x99, 0x06,
    0x3c, 0xde, 0x3d, 0x1c, 0x21, 0x82, 0x68, 0x46, 0x35, 0x38, 0x61, 0xea,
    0xd4, 0xc2, 0x65, 0x09, 0x39, 0x87, 0xb4, 0xd3, 0x5d, 0x3c, 0xa3, 0x79,
    0xe4, 0x01, 0x4e, 0xbf, 0x18, 0xba, 0x57, 0x3f, 0xdd, 0xea, 0x0a, 0x6b,
    0x99, 0xfb, 0x93, 0xfa, 0xab, 0xee, 0x08, 0xdf, 0x38, 0x23, 0xae, 0x8d,
    0xa8, 0x03, 0x13, 0xfe, 0x83, 0x88, 0xb0, 0xc2, 0xf9, 0x90, 0xa5, 0x1c,
    0x01, 0x6f, 0x71, 0x91, 0x42, 0x35, 0x81, 0x74, 0x71, 0x6c, 0xba, 0x86,
    0x48, 0xfe, 0x96, 0xd2, 0x88, 0x12, 0x36, 0x4e, 0xa6, 0x2f, 0xd1, 0xdb,
    0xfa, 0xbf, 0xdb, 0x84, 0x01, 0xfc, 0x7d, 0x7a, 0xac, 0x20, 0xae, 0xf5,
    0x95, 0xc9, 0xdc, 0x10, 0x5f, 0x4c, 0xae, 0x85, 0x01, 0x8b, 0xfe, 0x77,
    0x13, 0x01, 0xae, 0x39, 0x59, 0x7e, 0xbc, 0xfd, 0xc9, 0x42, 0xe4, 0x13,
    0x07, 0x3f, 0xa9, 0x74, 0xd9, 0xd5, 0xfc, 0xb9, 0x78, 0xbe, 0x97, 0xf5,
    0xe7, 0x36, 0x7f, 0xfa, 0x23, 0x30, 0xeb, 0xab, 0x92, 0xd3, 0xdc, 0x3f,
    0x7f, 0xc0, 0x77, 0x93, 0xf9, 0x88, 0xe3, 0x4e, 0x13, 0x53, 0x6d, 0x71,
    0x87, 0xe9, 0x24, 0x2b, 0xae, 0x26, 0xbf, 0x62, 0x51, 0x04, 0x42, 0xe1,
    0x13, 0x9d, 0xd8, 0x9f, 0x59, 0x87, 0x3f, 0xfc, 0x94, 0xff, 0xcf, 0x88,
    0x88, 0xe6, 0xeb, 0x6e, 0xc1, 0x96, 0x04, 0x27, 0xc8, 0xda, 0xfa, 0xe8,
    0x2e, 0xbb, 0x2c, 0x6e, 0xf4, 0xb4, 0x00, 0x7d, 0x8d, 0x3b, 0xef, 0x8b,
    0x18, 0xa9, 0x5f, 0x32, 0xa9, 0xf2, 0x3a, 0x7e, 0x65, 0x2d, 0x6e, 0x8d,
    0x75, 0x77, 0xf6, 0xa6, 0xd8, 0xf9, 0x6b, 0x51, 0xe6, 0x66, 0x52, 0x59,
    0x39, 0x97, 0x22, 0xda, 0xb2, 0xd6, 0x82, 0x5a, 0x6e, 0x61, 0x60, 0x16,
    0x48, 0x7b, 0xf1, 0xc3, 0x4d, 0x7f, 0x50, 0xfa, 0x4d, 0x58, 0x27, 0x30,
    0xc8, 0x96, 0xe0, 0x41, 0x4f, 0x6b, 0xeb, 0x88, 0xa2, 0x7a, 0xef, 0x8a,
    0x88, 0xc8, 0x50, 0x4b, 0x55, 0x66, 0xee, 0xbf, 0xc4, 0x01, 0x82, 0x4c,
    0xec, 0xde, 0x37, 0x64, 0xd6, 0x1e, 0xcf, 0x3e, 0x2e, 0xfe, 0x84, 0x68,
    0xbf, 0xa3, 0x68, 0x77, 0xa9, 0x03, 0xe4, 0xf8, 0xd7, 0xb2, 0x6e, 0xa3,
    0xc4, 0xc3, 0x36, 0x53, 0xf3, 0xdd, 0x7e, 0x4c, 0xf0, 0xe9, 0xb2, 0x44,
    0xe6, 0x60, 0x3d, 0x00, 0x9a, 0x08, 0xc3, 0x21, 0x17, 0x49, 0xda, 0x49,
    0xfb, 0x4c, 0x8b, 0xe9, 0x10, 0x66, 0xfe, 0xb7, 0xe0, 0xf9, 0xdd, 0xbf,
    0x41, 0xfe, 0x04, 0x9b, 0x7f, 0xe8, 0xd6, 0x2e, 0x4d, 0x0f, 0x7b, 0x10,
    0x73, 0x4c, 0xa1, 0x3e, 0x43, 0xb7, 0xcf, 0x94, 0x97, 0x7e, 0x24, 0xbb,
    0x87, 0xbf, 0x22, 0xb8, 0x3e, 0xeb, 0x9a, 0x3f, 0xe3, 0x86, 0xee, 0x21,
    0xbc, 0xf5, 0x44, 0xeb, 0x60, 0x2e, 0xe7, 0x8f, 0x89, 0xa4, 0x91, 0x61,
    0x28, 0x90, 0x85, 0x68, 0xe0, 0xa9, 0x62, 0x93, 0x86, 0x5a, 0x15, 0xbe,
    0xb2, 0x76, 0x83, 0xf2, 0x0f, 0x00, 0xc7, 0xb6, 0x57, 0xe9, 0x1f, 0x92,
    0x49, 0xfe, 0x50, 0x85, 0xbf, 0x39, 0x3d, 0xe4, 0x8b, 0x72, 0x2d, 0x49,
    0xbe, 0x05, 0x0a, 0x34, 0x56, 0x80, 0xc6, 0x1f, 0x46, 0x59, 0xc9, 0xfe,
    0x40, 0xfb, 0x78, 0x6d, 0x7a, 0xe5, 0x30, 0xe9, 0x81, 0x55, 0x75, 0x05,
    0x63, 0xd2, 0x22, 0xee, 0x2e, 0x6e, 0xb9, 0x18, 0xe5, 0x8a, 0x5a, 0x66,
    0xbd, 0x74, 0x30, 0xe3, 0x8b, 0x76, 0x22, 0x18, 0x1e, 0xef, 0x69, 0xe8,
    0x9d, 0x07, 0xa7, 0x9a, 0x87, 0x6c, 0x04, 0x4b, 0x74, 0x2b, 0xbe, 0x37,
    0x2f, 0x29, 0x9b, 0x60, 0x9d, 0x8b, 0x57, 0x55, 0x34, 0xca, 0x41, 0x25,
    0xae, 0x56, 0x92, 0x34, 0x1b, 0x9e, 0xbd, 0xfe, 0x74, 0xbd, 0x4e, 0x29,
    0xf0, 0x5e, 0x27, 0x94, 0xb0, 0x9e, 0x23, 0x9f, 0x4a, 0x0f, 0xa1, 0xdf,
    0xe7, 0xc4, 0xdb, 0xbe, 0x0f, 0x1a, 0x0b, 0x6c, 0xb0, 0xe1, 0x06, 0x7c,
    0x5a, 0x5b, 0x81, 0x1c, 0xb6, 0x12, 0xec, 0x6f, 0x3b, 0xbb, 0x84, 0x36,
    0xd5, 0x28, 0x16, 0xea, 0x51, 0xa8, 0x99, 0x24, 0x8f, 0xe7, 0xf8, 0xe9,
    0xce, 0xa1, 0x65, 0x96, 0x6f, 0x4e, 0x2f, 0xb7, 0x6f, 0x65, 0x39, 0xad,
    0xfd, 0x2e, 0xa0, 0x37, 0x32, 0x2f, 0xf3, 0x95, 0xa1, 0x3a, 0xa1, 0x9d,
    0x2c, 0x9e, 0xa1, 0x4b, 0x7e, 0xc9, 0x7e, 0x86, 0xaa, 0x16, 0x00, 0x82,
    0x1d, 0x36, 0xbf, 0x98, 0x0a, 0x82, 0x5b, 0xcc, 0xc4, 0x6a, 0xad, 0xa0,
    0x1f, 0x47, 0x98, 0xde, 0x8d, 0x68, 0x38, 0x3f, 0x33, 0xe2, 0x08, 0x3b,
    0x2a, 0x65, 0xd9, 0x2f, 0x53, 0x68, 0xb8, 0x78, 0xd0, 0x1d, 0xbb, 0x2a,
    0x73, 0x19, 0xba, 0x58, 0xea, 0xf1, 0x0a, 0xaa, 0xa6, 0xbe, 0x27, 0xd6,
    0x00, 0x6b, 0x4e, 0x43, 0x8e, 0x5b, 0x19, 0xc1, 0x37, 0x0f, 0xfb, 0x81,
    0x72, 0x10, 0xb6, 0x20, 0x32, 0xcd, 0xa2, 0x7c, 0x90, 0xd4, 0xf5, 0xcf,
    0x1c, 0xcb, 0x14, 0x24, 0x7a, 0x4d, 0xf5, 0xd5, 0xd9, 0xce, 0x6a, 0x64,
    0xc9, 0xd3, 0xa7, 0x36, 0x6f, 0x1d, 0xf1, 0xe9, 0x71, 0x6c, 0x3d, 0x02,
    0xa4, 0x62, 0xb1, 0x82, 0x5c, 0x13, 0x4b, 0x6b, 0x68, 0xe2, 0x31, 0xef,
    0xe4, 0x46, 0xfd, 0xe5, 0xa8, 0x29, 0xe9, 0x1e, 0xad, 0xff, 0x33, 0xdb,
    0x0b, 0xc0, 0x92, 0xb1, 0xef, 0xeb, 0xb3, 0x6f, 0x96, 0x7b, 0xdf, 0xcd,
    0x07, 0x19, 0x86, 0x60, 0x98, 0xcf, 0x95, 0xfe, 0x98, 0xdd, 0x29, 0xa6,
    0x35, 0x7b, 0x46, 0x13, 0x03, 0xa8, 0xd9, 0x7c, 0xb3, 0xdf, 0x9f, 0x14,
    0xb7, 0x34, 0x5a, 0xc4, 0x12, 0x81, 0xc5, 0x98, 0x25, 0x8d, 0x3e, 0xe3,
    0xd8, 0x2d, 0xe4, 0x54, 0xab, 0xb0, 0x13, 0xfd, 0xd1, 0x3f, 0x3b, 0xbf,
    0xa9, 0x45, 0x28, 0x8a, 0x2f, 0x9c, 0x1e, 0x2d, 0xe5, 0xab, 0x13, 0x95,
    0x97, 0xc3, 0x34, 0x37, 0x8d, 0x93, 0x66, 0x31, 0x81, 0xa0, 0x30, 0x23,
    0x06, 0x09, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x09, 0x15, 0x31,
    0x16, 0x04, 0x14, 0xa5, 0x23, 0x9b, 0x7e, 0xe6, 0x45, 0x71, 0xbf, 0x48,
    0xc6, 0x27, 0x3c, 0x96, 0x87, 0x63, 0xbd, 0x1f, 0xde, 0x72, 0x12, 0x30,
    0x79, 0x06, 0x09, 0x2b, 0x06, 0x01, 0x04, 0x01, 0x82, 0x37, 0x11, 0x01,
    0x31, 0x6c, 0x1e, 0x6a, 0x00, 0x4d, 0x00, 0x69, 0x00, 0x63, 0x00, 0x72,
    0x00, 0x6f, 0x00, 0x73, 0x00, 0x6f, 0x00, 0x66, 0x00, 0x74, 0x00, 0x20,
    0x00, 0x45, 0x00, 0x6e, 0x00, 0x68, 0x00, 0x61, 0x00, 0x6e, 0x00, 0x63,
    0x00, 0x65, 0x00, 0x64, 0x00, 0x20, 0x00, 0x52, 0x00, 0x53, 0x00, 0x41,
    0x00, 0x20, 0x00, 0x61, 0x00, 0x6e, 0x00, 0x64, 0x00, 0x20, 0x00, 0x41,
    0x00, 0x45, 0x00, 0x53, 0x00, 0x20, 0x00, 0x43, 0x00, 0x72, 0x00, 0x79,
    0x00, 0x70, 0x00, 0x74, 0x00, 0x6f, 0x00, 0x67, 0x00, 0x72, 0x00, 0x61,
    0x00, 0x70, 0x00, 0x68, 0x00, 0x69, 0x00, 0x63, 0x00, 0x20, 0x00, 0x50,
    0x00, 0x72, 0x00, 0x6f, 0x00, 0x76, 0x00, 0x69, 0x00, 0x64, 0x00, 0x65,
    0x00, 0x72, 0x30, 0x31, 0x30, 0x21, 0x30, 0x09, 0x06, 0x05, 0x2b, 0x0e,
    0x03, 0x02, 0x1a, 0x05, 0x00, 0x04, 0x14, 0x93, 0xa8, 0xb2, 0x7e, 0xb7,
    0xab, 0xf1, 0x1c, 0x3c, 0x36, 0x58, 0xdc, 0x67, 0x6d, 0x42, 0xa6, 0xfc,
    0x53, 0x01, 0xe6, 0x04, 0x08, 0x77, 0x57, 0x22, 0xa1, 0x7d, 0xb9, 0xa2,
    0x69, 0x02, 0x02, 0x08, 0x00
};

static void test_client_cert_authentication(void)
{
    HINTERNET ses, req, con;
    BOOL ret;
    CRYPT_DATA_BLOB pfx;
    HCERTSTORE store;
    const CERT_CONTEXT *cert;

    ses = WinHttpOpen( L"winetest", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0 );
    ok( ses != NULL, "failed to open session %lu\n", GetLastError() );

    con = WinHttpConnect( ses, L"test.winehq.org", 443, 0 );
    ok( con != NULL, "failed to open a connection %lu\n", GetLastError() );

    req = WinHttpOpenRequest( con, NULL, L"/tests/clientcert/", NULL, NULL, NULL, WINHTTP_FLAG_SECURE );
    ok( req != NULL, "failed to open a request %lu\n", GetLastError() );

    ret = WinHttpSendRequest( req, NULL, 0, NULL, 0, 0, 0 );
    ok( ret, "failed to send request %lu\n", GetLastError() );
    if (!ret) goto done;

    SetLastError( 0xdeadbeef );
    ret = WinHttpReceiveResponse( req, NULL );
    ok( !ret, "unexpected success\n" );
    ok( GetLastError() == ERROR_WINHTTP_CLIENT_AUTH_CERT_NEEDED, "got %lu\n", GetLastError() );

    /* it asks again, and not for the first request's answer */
    ret = WinHttpSendRequest( req, NULL, 0, NULL, 0, 0, 0 );
    ok( ret, "failed to send request %lu\n", GetLastError() );
    SetLastError( 0xdeadbeef );
    ret = WinHttpReceiveResponse( req, NULL );
    ok( !ret, "unexpected success\n" );
    ok( GetLastError() == ERROR_WINHTTP_CLIENT_AUTH_CERT_NEEDED, "got %lu\n", GetLastError() );

    pfx.pbData = (BYTE *)pfxdata;
    pfx.cbData = sizeof(pfxdata);
    store = PFXImportCertStore( &pfx, NULL, CRYPT_EXPORTABLE|CRYPT_USER_KEYSET|PKCS12_NO_PERSIST_KEY );
    ok( store != NULL, "got %lu\n", GetLastError() );

    cert = CertFindCertificateInStore( store, X509_ASN_ENCODING, 0, CERT_FIND_ANY, NULL, NULL );
    ok( cert != NULL, "got %lu\n", GetLastError() );

    ret = WinHttpSetOption( req, WINHTTP_OPTION_CLIENT_CERT_CONTEXT, (void *)cert, sizeof(*cert) );
    ok( ret, "failed to set client cert %lu\n", GetLastError() );

    ret = WinHttpSendRequest( req, NULL, 0, NULL, 0, 0, 0 );
    ok( ret, "failed to send request %lu\n", GetLastError() );

    SetLastError( 0xdeadbeef );
    ret = WinHttpReceiveResponse( req, NULL );
    todo_wine {
    ok( !ret, "unexpected success\n" );
    ok( GetLastError() == ERROR_WINHTTP_SECURE_FAILURE || GetLastError() == SEC_E_CERT_EXPIRED, /* win8 */
        "got %lu\n", GetLastError() );
    }

    CertFreeCertificateContext( cert );
    CertCloseStore( store, 0 );
    WinHttpCloseHandle( req );
    WinHttpCloseHandle( con );
    WinHttpCloseHandle( ses );

    /* the server goes on without a certificate */
    ses = WinHttpOpen( L"winetest", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0 );
    ok( ses != NULL, "failed to open session %lu\n", GetLastError() );
    con = WinHttpConnect( ses, L"test.winehq.org", 443, 0 );
    ok( con != NULL, "failed to open a connection %lu\n", GetLastError() );
    req = WinHttpOpenRequest( con, NULL, L"/tests/clientcert/", NULL, NULL, NULL, WINHTTP_FLAG_SECURE );
    ok( req != NULL, "failed to open a request %lu\n", GetLastError() );
    ret = WinHttpSetOption( req, WINHTTP_OPTION_CLIENT_CERT_CONTEXT, NULL, 0 );
    ok( ret, "got %lu\n", GetLastError() );
    ret = WinHttpSendRequest( req, NULL, 0, NULL, 0, 0, 0 );
    ok( ret, "failed to send request %lu\n", GetLastError() );
    ret = WinHttpReceiveResponse( req, NULL );
    ok( ret, "got %lu\n", GetLastError() );
done:
    WinHttpCloseHandle( req );
    WinHttpCloseHandle( con );
    WinHttpCloseHandle( ses );
}

static void test_connection_cache(int port)
{
    HINTERNET ses, con, req;
    DWORD status, size;
    char buffer[256];
    BOOL ret;

    ses = WinHttpOpen(L"winetest", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0);
    ok(ses != NULL, "failed to open session %lu\n", GetLastError());

    con = WinHttpConnect(ses, L"localhost", port, 0);
    ok(con != NULL, "failed to open a connection %lu\n", GetLastError());

    req = WinHttpOpenRequest(con, L"GET", L"/cached", NULL, NULL, NULL, 0);
    ok(req != NULL, "failed to open a request %lu\n", GetLastError());
    ret = WinHttpSendRequest(req, NULL, 0, NULL, 0, 0, 0);
    ok(ret, "failed to send request %lu\n", GetLastError());
    ret = WinHttpReceiveResponse(req, NULL);
    ok(ret, "failed to receive response %lu\n", GetLastError());
    size = sizeof(status);
    ret = WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER, NULL, &status, &size, NULL);
    ok(ret, "failed to query status code %lu\n", GetLastError());
    ok(status == HTTP_STATUS_OK, "request failed unexpectedly %lu\n", status);
    ret = WinHttpReadData(req, buffer, sizeof buffer, &size);
    ok(ret, "failed to read data %lu\n", GetLastError());
    ok(!size, "got size %lu.\n", size);
    WinHttpCloseHandle(req);

    req = WinHttpOpenRequest(con, L"GET", L"/cached", NULL, NULL, NULL, 0);
    ok(req != NULL, "failed to open a request %lu\n", GetLastError());
    ret = WinHttpSendRequest(req, L"Connection: close", ~0u, NULL, 0, 0, 0);
    ok(ret, "failed to send request %lu\n", GetLastError());
    ret = WinHttpReceiveResponse(req, NULL);
    ok(ret, "failed to receive response %lu\n", GetLastError());
    size = sizeof(status);
    ret = WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER, NULL, &status, &size, NULL);
    ok(ret, "failed to query status code %lu\n", GetLastError());
    ok(status == HTTP_STATUS_OK, "request failed unexpectedly %lu\n", status);
    ret = WinHttpReadData(req, buffer, sizeof buffer, &size);
    ok(ret, "failed to read data %lu\n", GetLastError());
    ok(!size, "got size %lu.\n", size);
    WinHttpCloseHandle(req);

    req = WinHttpOpenRequest(con, L"GET", L"/notcached", NULL, NULL, NULL, 0);
    ok(req != NULL, "failed to open a request %lu\n", GetLastError());
    ret = WinHttpSendRequest(req, L"Connection: close", ~0u, NULL, 0, 0, 0);
    ok(ret, "failed to send request %lu\n", GetLastError());
    ret = WinHttpReceiveResponse(req, NULL);
    ok(ret, "failed to receive response %lu\n", GetLastError());
    size = sizeof(status);
    ret = WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER, NULL, &status, &size, NULL);
    ok(ret, "failed to query status code %lu\n", GetLastError());
    ok(status == HTTP_STATUS_OK, "request failed unexpectedly %lu\n", status);
    WinHttpCloseHandle(req);

    WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
}

static void test_decompression(void)
{
    HINTERNET ses, req, con;
    DWORD decompression, len, status, size;
    BOOL ret;

    ses = WinHttpOpen( L"winetest", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0 );
    ok( ses != NULL, "got %lu\n", GetLastError() );

    decompression = WINHTTP_DECOMPRESSION_FLAG_ALL;
    ret = WinHttpSetOption( ses, WINHTTP_OPTION_DECOMPRESSION, &decompression, sizeof(decompression) );
    ok( ret, "got %lu\n", GetLastError() );

    con = WinHttpConnect( ses, L"test.winehq.org", 0, 0 );
    ok( con != NULL, "got %lu\n", GetLastError() );

    req = WinHttpOpenRequest( con, NULL, L"tests/gzip.php", NULL, NULL, NULL, 0 );
    ok( req != NULL, "got %lu\n", GetLastError() );

    ret = WinHttpSendRequest( req, NULL, 0, NULL, 0, 0, 0 );
    ok( ret, "got %lu\n", GetLastError() );

    ret = WinHttpReceiveResponse( req, NULL );
    ok( ret, "got %lu\n", GetLastError() );

    status = 0xdeadbeef;
    size = sizeof(status);
    ret = WinHttpQueryHeaders( req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL, &status, &size, NULL );
    ok( ret, "got %lu\n", GetLastError() );
    ok( status == HTTP_STATUS_OK, "got %lu\n", status );

    len = 0xdeadbeef;
    size = sizeof(len);
    ret = WinHttpQueryHeaders( req, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER, NULL, &len, &size, 0 );
    ok( !ret && GetLastError() == ERROR_WINHTTP_HEADER_NOT_FOUND, "got %lu\n", GetLastError() );
    ok( len == 0xdeadbeef, "got %lu\n", len );

    for (;;)
    {
        char buf[4096];

        size = 0;
        ret = WinHttpReadData( req, buf, sizeof(buf), &size );
        ok( ret, "got %lu\n", GetLastError() );
        if (!ret || !size) break;
    }

    WinHttpCloseHandle( req );
    WinHttpCloseHandle( con );
    WinHttpCloseHandle( ses );
}

static void CALLBACK status_callback( HINTERNET req, DWORD_PTR ctx, DWORD status, void *buf, DWORD buflen )
{
    HANDLE wait = (HANDLE)ctx;
    DWORD size, code;
    char data[32];
    BOOL ret;

    switch (status)
    {
    case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
        ret = WinHttpWriteData( req, "data", 4, NULL );
        ok( ret, "got %lu\n", GetLastError() );
        break;

    case WINHTTP_CALLBACK_STATUS_WRITE_COMPLETE:
        ret = WinHttpReceiveResponse( req, 0 );
        ok( ret, "got %lu\n", GetLastError() );
        break;

    case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE:
        code = 0xdeadbeef;
        size = sizeof(code);
        ret = WinHttpQueryHeaders( req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL, &code, &size, NULL );
        ok( ret, "got %lu\n", GetLastError() );
        ok( code == HTTP_STATUS_OK, "got %lu\n", code );

        ret = WinHttpQueryDataAvailable( req, NULL );
        ok( ret, "got %lu\n", GetLastError() );
        break;

    case WINHTTP_CALLBACK_STATUS_DATA_AVAILABLE:
        ret = WinHttpReadData( req, data, sizeof(data), NULL );
        ok( ret, "got %lu\n", GetLastError() );
        break;

    case WINHTTP_CALLBACK_STATUS_READ_COMPLETE:
        SetEvent( wait );
        break;

    default:
        ok( 0, "unexpected status %08lx\n", status );
        break;
    }
}

static void test_recursive_async(void)
{
    HINTERNET ses, req, con;
    HANDLE wait = CreateEventW( NULL, 0, 0, NULL );
    DWORD err;
    BOOL ret;

    ses = WinHttpOpen( L"winetest", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, WINHTTP_FLAG_ASYNC );
    ok( ses != NULL, "got %lu\n", GetLastError() );

    con = WinHttpConnect( ses, L"test.winehq.org", 0, 0 );
    ok( con != NULL, "got %lu\n", GetLastError() );

    req = WinHttpOpenRequest( con, L"POST", L"tests/post.php", NULL, NULL, NULL, 0 );
    ok( req != NULL, "got %lu\n", GetLastError() );

    WinHttpSetStatusCallback( req, status_callback, WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS, 0 );

    ret = WinHttpSendRequest( req, NULL, 0, NULL, 0, 4, (DWORD_PTR)wait );
    ok( ret, "got %lu\n", GetLastError() );
    err = WaitForSingleObject( wait, 10000 );
    ok( err == WAIT_OBJECT_0, "got %08lx\n", err );

    WinHttpCloseHandle( req );
    WinHttpCloseHandle( con );
    WinHttpCloseHandle( ses );
    CloseHandle( wait );
}

static const WCHAR ConnectionsW[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Internet Settings\\Connections";
static const WCHAR DefaultConnectionSettingsW[] = L"DefaultConnectionSettings";

struct proxy_test_server
{
    SOCKET listen_sock;
    int port;
    volatile LONG stop;
    CRITICAL_SECTION cs;
    char last_line[256];
    char last_raw[1024];
    LONG hits;
    LONG accept_count;
    LONG connect_hits;
    LONG pac_hits;
    LONG missing_pac_hits;
    int pac_proxy_port;
    int pac_proxy_port2;
    int dead_port;
    int connect_status;
    BOOL keep_alive;
};

static DWORD WINAPI proxy_test_server_thread( LPVOID param )
{
    struct proxy_test_server *srv = param;

    while (!InterlockedCompareExchange( &srv->stop, 0, 0 ))
    {
        fd_set fds;
        struct timeval tv = { 0, 50000 };
        SOCKET c;

        FD_ZERO( &fds );
        FD_SET( srv->listen_sock, &fds );
        if (select( 0, &fds, NULL, NULL, &tv ) <= 0) continue;
        c = accept( srv->listen_sock, NULL, NULL );
        if (c == INVALID_SOCKET) continue;
        InterlockedIncrement( &srv->accept_count );

        for (;;)
        {
            char buf[1024], line[256];
            int r, total = 0;
            char *eol;
            BOOL is_connect;

            buf[0] = 0;
            while (total < (int)sizeof(buf) - 1)
            {
                r = recv( c, buf + total, sizeof(buf) - 1 - total, 0 );
                if (r <= 0) break;
                total += r;
                buf[total] = 0;
                if (strstr( buf, "\r\n\r\n" )) break;
            }
            if (!total) break;

            eol = strpbrk( buf, "\r\n" );
            if (eol)
            {
                size_t n = min( (size_t)(eol - buf), sizeof(line) - 1 );
                memcpy( line, buf, n );
                line[n] = 0;
            }
            else
            {
                lstrcpynA( line, buf, sizeof(line) );
            }
            is_connect = !strncmp( line, "CONNECT ", 8 );

            if (strstr( line, "/huge.pac" ))
            {
                static const char hdr[] =
                    "HTTP/1.1 200 OK\r\nContent-Type: application/x-ns-proxy-autoconfig\r\n"
                    "Content-Length: 1048590\r\nConnection: close\r\n\r\n";
                char chunk[4096];
                int rem = 1048590;
                send( c, hdr, sizeof(hdr) - 1, 0 );
                memset( chunk, ' ', sizeof(chunk) );
                while (rem > 0)
                {
                    int n = min( rem, (int)sizeof(chunk) );
                    if (send( c, chunk, n, 0 ) <= 0) break;
                    rem -= n;
                }
                break;
            }
            if (strstr( line, "/privacy.pac" ))
            {
                char pac[256], resp[512];
                int plen, rlen;
                plen = sprintf( pac,
                    "function FindProxyForURL(url, host) { if (url.indexOf('?') >= 0 || url.indexOf('secret') >= 0) return 'PROXY 127.0.0.1:%d'; return 'PROXY 127.0.0.1:%d'; }\r\n",
                    srv->dead_port, srv->pac_proxy_port );
                rlen = sprintf( resp,
                    "HTTP/1.1 200 OK\r\nContent-Type: application/x-ns-proxy-autoconfig\r\n"
                    "Content-Length: %d\r\nConnection: close\r\n\r\n%s", plen, pac );
                send( c, resp, rlen, 0 );
                break;
            }
            if (strstr( line, "/auto_routing.pac" ) || strstr( line, "/failover_" ) ||
                strstr( line, "/pac_thread_" ))
            {
                char pac[256], resp[512];
                int plen, rlen;
                if (strstr( line, "/auto_routing.pac" ))
                    InterlockedIncrement( &srv->pac_hits );
                if (strstr( line, "/failover_live.pac" ))
                    plen = sprintf( pac,
                        "function FindProxyForURL(url, host) { return 'SOCKS 127.0.0.1:%d; PROXY 127.0.0.1:%d; PROXY 127.0.0.1:%d'; }\r\n",
                        srv->dead_port, srv->dead_port, srv->pac_proxy_port );
                else if (strstr( line, "/failover_direct.pac" ))
                    plen = sprintf( pac,
                        "function FindProxyForURL(url, host) { return 'PROXY 127.0.0.1:%d; DIRECT'; }\r\n",
                        srv->dead_port );
                else if (strstr( line, "/failover_nodirect.pac" ))
                    plen = sprintf( pac,
                        "function FindProxyForURL(url, host) { return 'PROXY 127.0.0.1:%d'; }\r\n",
                        srv->dead_port );
                else if (strstr( line, "/pac_thread_a.pac" ))
                    plen = sprintf( pac,
                        "function FindProxyForURL(url, host) { return 'PROXY 127.0.0.1:%d'; }\r\n",
                        srv->pac_proxy_port );
                else if (strstr( line, "/pac_thread_b.pac" ))
                    plen = sprintf( pac,
                        "function FindProxyForURL(url, host) { return 'PROXY 127.0.0.1:%d'; }\r\n",
                        srv->pac_proxy_port2 );
                else
                    plen = sprintf( pac,
                        "function FindProxyForURL(url, host) { return 'PROXY 127.0.0.1:%d'; }\r\n",
                        srv->pac_proxy_port );
                rlen = sprintf( resp,
                    "HTTP/1.1 200 OK\r\nContent-Type: application/x-ns-proxy-autoconfig\r\n"
                    "Content-Length: %d\r\nConnection: close\r\n\r\n%s", plen, pac );
                send( c, resp, rlen, 0 );
                break;
            }
            else if (strstr( line, "/missing_routing.pac" ))
            {
                static const char notfound[] =
                    "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
                InterlockedIncrement( &srv->missing_pac_hits );
                send( c, notfound, sizeof(notfound) - 1, 0 );
                break;
            }
            else
            {
                EnterCriticalSection( &srv->cs );
                lstrcpynA( srv->last_line, line, sizeof(srv->last_line) );
                lstrcpynA( srv->last_raw, buf, sizeof(srv->last_raw) );
                LeaveCriticalSection( &srv->cs );
                InterlockedIncrement( &srv->hits );
                if (is_connect)
                {
                    InterlockedIncrement( &srv->connect_hits );
                    if (srv->connect_status == 407)
                    {
                        static const char resp407[] =
                            "HTTP/1.1 407 Proxy Authentication Required\r\n"
                            "Proxy-Authenticate: Basic realm=\"test\"\r\n"
                            "Content-Length: 4\r\nConnection: close\r\n\r\nauth";
                        send( c, resp407, sizeof(resp407) - 1, 0 );
                    }
                    else if (srv->connect_status == 502)
                    {
                        static const char resp502[] =
                            "HTTP/1.1 502 Bad Gateway\r\n"
                            "Content-Length: 3\r\nConnection: close\r\n\r\nbad";
                        send( c, resp502, sizeof(resp502) - 1, 0 );
                    }
                    else if (srv->connect_status == 302)
                    {
                        static const char resp302[] =
                            "HTTP/1.1 302 Found\r\nLocation: http://elsewhere.invalid/from-the-proxy\r\n"
                            "Set-Cookie: proxycookie=1; Path=/\r\n"
                            "Content-Length: 5\r\nConnection: close\r\n\r\nfound";
                        send( c, resp302, sizeof(resp302) - 1, 0 );
                    }
                    else if (srv->connect_status == 101)
                    {
                        static const char resp101[] =
                            "HTTP/1.1 101 Switching Protocols\r\n"
                            "Content-Length: 0\r\nConnection: close\r\n\r\n";
                        send( c, resp101, sizeof(resp101) - 1, 0 );
                    }
                    break;
                }
                if (strstr( line, "/origin-407" ))
                {
                    static const char o407[] =
                        "HTTP/1.1 407 Proxy Authentication Required\r\n"
                        "Proxy-Authenticate: Basic realm=\"origin\"\r\n"
                        "Content-Length: 6\r\nConnection: close\r\n\r\norigin";
                    send( c, o407, sizeof(o407) - 1, 0 );
                    break;
                }
                if (srv->keep_alive)
                {
                    static const char ok_ka[] =
                        "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: keep-alive\r\n\r\nok";
                    send( c, ok_ka, sizeof(ok_ka) - 1, 0 );
                    continue;
                }
                else
                {
                    static const char ok_resp[] =
                        "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok";
                    send( c, ok_resp, sizeof(ok_resp) - 1, 0 );
                    break;
                }
            }
        }
        closesocket( c );
    }
    return 0;
}

static void proxy_test_server_reset( struct proxy_test_server *srv )
{
    EnterCriticalSection( &srv->cs );
    srv->last_line[0] = 0;
    srv->last_raw[0] = 0;
    LeaveCriticalSection( &srv->cs );
    InterlockedExchange( &srv->hits, 0 );
    InterlockedExchange( &srv->accept_count, 0 );
    InterlockedExchange( &srv->connect_hits, 0 );
}

static void proxy_test_server_get_raw( struct proxy_test_server *srv, char *out, size_t out_len )
{
    EnterCriticalSection( &srv->cs );
    lstrcpynA( out, srv->last_raw, out_len );
    LeaveCriticalSection( &srv->cs );
}

static void proxy_test_server_get_line( struct proxy_test_server *srv, char *out, size_t out_len )
{
    EnterCriticalSection( &srv->cs );
    lstrcpynA( out, srv->last_line, out_len );
    LeaveCriticalSection( &srv->cs );
}

static HANDLE proxy_test_server_start( struct proxy_test_server *srv )
{
    struct sockaddr_in sa;
    int salen = sizeof(sa);

    memset( srv, 0, sizeof(*srv) );
    InitializeCriticalSection( &srv->cs );
    srv->listen_sock = socket( AF_INET, SOCK_STREAM, 0 );
    ok( srv->listen_sock != INVALID_SOCKET, "socket failed\n" );
    memset( &sa, 0, sizeof(sa) );
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl( INADDR_LOOPBACK );
    ok( bind( srv->listen_sock, (struct sockaddr *)&sa, sizeof(sa) ) == 0, "bind failed\n" );
    ok( getsockname( srv->listen_sock, (struct sockaddr *)&sa, &salen ) == 0, "getsockname failed\n" );
    srv->port = ntohs( sa.sin_port );
    ok( listen( srv->listen_sock, 8 ) == 0, "listen failed\n" );
    return CreateThread( NULL, 0, proxy_test_server_thread, srv, 0, NULL );
}

static void proxy_test_server_stop( struct proxy_test_server *srv, HANDLE thread )
{
    InterlockedExchange( &srv->stop, 1 );
    WaitForSingleObject( thread, 3000 );
    CloseHandle( thread );
    closesocket( srv->listen_sock );
    DeleteCriticalSection( &srv->cs );
}

static void write_ie_proxy_settings( DWORD flags, const char *proxy, const char *bypass, const char *pac )
{
    DWORD plen = proxy ? strlen( proxy ) : 0;
    DWORD blen = bypass ? strlen( bypass ) : 0;
    DWORD alen = pac ? strlen( pac ) : 0;
    DWORD size = 12 + 4 + plen + 4 + blen + 4 + alen + 40;
    BYTE *buf = calloc( 1, size );
    DWORD *d = (DWORD *)buf;
    BYTE *p;
    HKEY key;

    d[0] = 0x46;
    d[1] = 0;
    d[2] = flags;
    p = buf + 12;
    *(DWORD *)p = plen; p += 4;
    if (plen) { memcpy( p, proxy, plen ); p += plen; }
    *(DWORD *)p = blen; p += 4;
    if (blen) { memcpy( p, bypass, blen ); p += blen; }
    *(DWORD *)p = alen; p += 4;
    if (alen) { memcpy( p, pac, alen ); p += alen; }

    if (!RegCreateKeyExW( HKEY_CURRENT_USER, ConnectionsW, 0, NULL, 0, KEY_WRITE, NULL, &key, NULL ))
    {
        RegSetValueExW( key, DefaultConnectionSettingsW, 0, REG_BINARY, buf, size );
        RegCloseKey( key );
    }
    free( buf );
}

static void delete_ie_proxy_settings( void )
{
    HKEY key;
    if (!RegOpenKeyExW( HKEY_CURRENT_USER, ConnectionsW, 0, KEY_WRITE, &key ))
    {
        RegDeleteValueW( key, DefaultConnectionSettingsW );
        RegCloseKey( key );
    }
}

static BOOL send_simple_req( DWORD access, const WCHAR *proxy, const WCHAR *bypass,
                             const WCHAR *host, INTERNET_PORT port, const WCHAR *path, BOOL secure )
{
    HINTERNET ses, con, req;
    BOOL ret = FALSE;

    ses = WinHttpOpen( L"winetest-proxy", access, proxy, bypass, 0 );
    if (!ses) return FALSE;
    WinHttpSetTimeouts( ses, 2000, 2000, 2000, 2000 );
    con = WinHttpConnect( ses, host, port, 0 );
    if (con)
    {
        req = WinHttpOpenRequest( con, L"GET", path, NULL, WINHTTP_NO_REFERER,
                                  WINHTTP_DEFAULT_ACCEPT_TYPES, secure ? WINHTTP_FLAG_SECURE : 0 );
        if (req)
        {
            ret = WinHttpSendRequest( req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, NULL, 0, 0, 0 );
            if (ret && !secure) ret = WinHttpReceiveResponse( req, NULL );
            WinHttpCloseHandle( req );
        }
        WinHttpCloseHandle( con );
    }
    WinHttpCloseHandle( ses );
    return ret;
}

struct pac_race_arg
{
    const WCHAR *pac_url;
    const WCHAR *expected_proxy;
    LONG mismatches;
    LONG ok_count;
};

static DWORD WINAPI pac_race_thread( LPVOID p )
{
    struct pac_race_arg *a = p;
    HINTERNET ses;
    int i;

    ses = WinHttpOpen( L"winetest-pac-race", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0 );
    if (!ses) return 1;
    for (i = 0; i < 8; i++)
    {
        WINHTTP_AUTOPROXY_OPTIONS opts = {0};
        WINHTTP_PROXY_INFO info = {0};
        WCHAR url[64];

        swprintf( url, ARRAY_SIZE(url), L"http://race%d.invalid/test", i );
        opts.dwFlags = WINHTTP_AUTOPROXY_CONFIG_URL;
        opts.lpszAutoConfigUrl = a->pac_url;
        if (WinHttpGetProxyForUrl( ses, url, &opts, &info ))
        {
            if (info.dwAccessType == WINHTTP_ACCESS_TYPE_NAMED_PROXY &&
                info.lpszProxy && !wcscmp( info.lpszProxy, a->expected_proxy ))
                InterlockedIncrement( &a->ok_count );
            else
                InterlockedIncrement( &a->mismatches );
            GlobalFree( info.lpszProxy );
            GlobalFree( info.lpszProxyBypass );
        }
        else
            InterlockedIncrement( &a->mismatches );
    }
    WinHttpCloseHandle( ses );
    return 0;
}

static int get_dead_port( void )
{
    SOCKET s = socket( AF_INET, SOCK_STREAM, 0 );
    struct sockaddr_in sa;
    int len = sizeof(sa), port = 0;
    if (s != INVALID_SOCKET)
    {
        memset( &sa, 0, sizeof(sa) );
        sa.sin_family = AF_INET;
        sa.sin_addr.s_addr = htonl( INADDR_LOOPBACK );
        if (!bind( s, (struct sockaddr *)&sa, sizeof(sa) ) &&
            !getsockname( s, (struct sockaddr *)&sa, &len ))
            port = ntohs( sa.sin_port );
        closesocket( s );
    }
    return port;
}

struct deadline_srv
{
    SOCKET listen_sock;
    int port;
    int mode; /* 0 = hang, 1 = 1 B/s headers, 2 = 1 B/s body */
    volatile LONG stop;
};

struct deadline_cli
{
    WCHAR url[128];
    BOOL ret;
    DWORD err;
    ULONGLONG elapsed;
};

static DWORD WINAPI deadline_server_thread( LPVOID param )
{
    struct deadline_srv *srv = param;
    static const char hdr_slow[] =
        "HTTP/1.1 200 OK\r\nContent-Type: application/x-ns-proxy-autoconfig\r\n"
        "Content-Length: 2\r\nConnection: close\r\n\r\n{}";
    static const char body_hdr[] =
        "HTTP/1.1 200 OK\r\nContent-Type: application/x-ns-proxy-autoconfig\r\n"
        "Content-Length: 100\r\nConnection: close\r\n\r\n";

    while (!InterlockedCompareExchange( &srv->stop, 0, 0 ))
    {
        fd_set fds;
        struct timeval tv = { 0, 50000 };
        SOCKET c;
        char buf[1024];
        int total = 0, i, j;

        FD_ZERO( &fds );
        FD_SET( srv->listen_sock, &fds );
        if (select( 0, &fds, NULL, NULL, &tv ) <= 0) continue;
        c = accept( srv->listen_sock, NULL, NULL );
        if (c == INVALID_SOCKET) continue;

        if (srv->mode == 0)
        {
            while (!InterlockedCompareExchange( &srv->stop, 0, 0 ))
                Sleep( 50 );
        }
        else
        {
            while (total < (int)sizeof(buf) - 1 && !InterlockedCompareExchange( &srv->stop, 0, 0 ))
            {
                int r = recv( c, buf + total, sizeof(buf) - 1 - total, 0 );
                if (r <= 0) break;
                total += r;
                buf[total] = 0;
                if (strstr( buf, "\r\n\r\n" )) break;
            }
            if (srv->mode == 1)
            {
                for (i = 0; i < (int)sizeof(hdr_slow) - 1 && !InterlockedCompareExchange( &srv->stop, 0, 0 ); i++)
                {
                    if (send( c, hdr_slow + i, 1, 0 ) <= 0) break;
                    for (j = 0; j < 10 && !InterlockedCompareExchange( &srv->stop, 0, 0 ); j++)
                        Sleep( 100 );
                }
            }
            else
            {
                send( c, body_hdr, sizeof(body_hdr) - 1, 0 );
                for (i = 0; i < 100 && !InterlockedCompareExchange( &srv->stop, 0, 0 ); i++)
                {
                    if (send( c, " ", 1, 0 ) <= 0) break;
                    for (j = 0; j < 10 && !InterlockedCompareExchange( &srv->stop, 0, 0 ); j++)
                        Sleep( 100 );
                }
            }
        }
        closesocket( c );
    }
    return 0;
}

static DWORD WINAPI deadline_client_thread( LPVOID param )
{
    struct deadline_cli *ctx = param;
    HINTERNET ses;
    WINHTTP_AUTOPROXY_OPTIONS opts = {0};
    WINHTTP_PROXY_INFO info = {0};
    ULONGLONG t0;

    ses = WinHttpOpen( L"winetest-c7", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0 );
    opts.dwFlags = WINHTTP_AUTOPROXY_CONFIG_URL;
    opts.lpszAutoConfigUrl = ctx->url;
    t0 = GetTickCount64();
    SetLastError( 0xdeadbeef );
    ctx->ret = WinHttpGetProxyForUrl( ses, L"http://deadline.invalid/", &opts, &info );
    ctx->err = GetLastError();
    ctx->elapsed = GetTickCount64() - t0;
    if (ctx->ret)
    {
        GlobalFree( info.lpszProxy );
        GlobalFree( info.lpszProxyBypass );
    }
    WinHttpCloseHandle( ses );
    return 0;
}

struct s9_srv
{
    SOCKET listen_sock;
    int port;
    volatile LONG stop;
    LONG req_count;
    char body1[64];
    int body2_len;
    int body3_len;
};

static int recv_optional_body( SOCKET c, const char *hdr_buf, int total, char *out, int out_sz )
{
    const char *sep = strstr( hdr_buf, "\r\n\r\n" );
    int got = 0;

    if (sep)
    {
        int hdr_len = (int)(sep + 4 - hdr_buf);
        int extra = total - hdr_len;
        if (extra > 0)
        {
            int copy = min( extra, out_sz - 1 );
            memcpy( out, sep + 4, copy );
            got = copy;
        }
    }
    while (got < out_sz - 1)
    {
        fd_set fds;
        struct timeval tv = { 0, 250000 };
        int r;
        FD_ZERO( &fds );
        FD_SET( c, &fds );
        if (select( 0, &fds, NULL, NULL, &tv ) <= 0) break;
        r = recv( c, out + got, out_sz - 1 - got, 0 );
        if (r <= 0) break;
        got += r;
    }
    out[got] = 0;
    return got;
}

static DWORD WINAPI s9_server_thread( LPVOID param )
{
    struct s9_srv *srv = param;

    while (!InterlockedCompareExchange( &srv->stop, 0, 0 ))
    {
        fd_set fds;
        struct timeval tv = { 0, 50000 };
        SOCKET c;

        FD_ZERO( &fds );
        FD_SET( srv->listen_sock, &fds );
        if (select( 0, &fds, NULL, NULL, &tv ) <= 0) continue;
        c = accept( srv->listen_sock, NULL, NULL );
        if (c == INVALID_SOCKET) continue;

        for (;;)
        {
            char buf[1024], body[64];
            int total = 0, blen;
            LONG idx;

            buf[0] = 0;
            while (total < (int)sizeof(buf) - 1)
            {
                int r;
                fd_set rfds;
                struct timeval rtv = { 1, 0 };
                FD_ZERO( &rfds );
                FD_SET( c, &rfds );
                if (select( 0, &rfds, NULL, NULL, &rtv ) <= 0) break;
                r = recv( c, buf + total, sizeof(buf) - 1 - total, 0 );
                if (r <= 0) break;
                total += r;
                buf[total] = 0;
                if (strstr( buf, "\r\n\r\n" )) break;
            }
            if (!total) break;

            blen = recv_optional_body( c, buf, total, body, sizeof(body) );
            idx = InterlockedIncrement( &srv->req_count );
            if (idx == 1)
            {
                static const char r401[] =
                    "HTTP/1.1 401 Unauthorized\r\n"
                    "WWW-Authenticate: Basic realm=\"s9\"\r\n"
                    "Content-Length: 0\r\nConnection: close\r\n\r\n";
                lstrcpynA( srv->body1, body, sizeof(srv->body1) );
                send( c, r401, sizeof(r401) - 1, 0 );
                break;
            }
            else if (idx == 2)
            {
                static const char r307[] =
                    "HTTP/1.1 307 Temporary Redirect\r\n"
                    "Location: /s9-final\r\n"
                    "Content-Length: 0\r\nConnection: close\r\n\r\n";
                srv->body2_len = blen;
                send( c, r307, sizeof(r307) - 1, 0 );
                break;
            }
            else
            {
                static const char r200[] =
                    "HTTP/1.1 200 OK\r\n"
                    "Content-Length: 2\r\nConnection: close\r\n\r\nok";
                srv->body3_len = blen;
                send( c, r200, sizeof(r200) - 1, 0 );
                break;
            }
        }
        closesocket( c );
    }
    return 0;
}

static void test_proxy_routing(void)
{
    struct proxy_test_server p1, p2, direct;
    HANDLE t1, t2, td;
    WCHAR proxy_str[128], bypass_str[128];
    char line[256], expected[128], pac_urlA[128];
    WCHAR pac_urlW[128];
    BYTE *saved = NULL;
    DWORD saved_len = 0, saved_type = 0;
    BOOL had_saved = FALSE;
    HKEY key;
    BOOL is_wine;

    t1 = proxy_test_server_start( &p1 );
    t2 = proxy_test_server_start( &p2 );
    td = proxy_test_server_start( &direct );
    p2.pac_proxy_port = p1.port;

    /* 1. NAMED_PROXY fixed proxy (no registry writes). */
    proxy_test_server_reset( &p1 );
    swprintf( proxy_str, ARRAY_SIZE(proxy_str), L"127.0.0.1:%d", p1.port );
    ok( send_simple_req( WINHTTP_ACCESS_TYPE_NAMED_PROXY, proxy_str, NULL,
                         L"example.invalid", 8080, L"/fixed", FALSE ), "fixed proxy failed\n" );
    proxy_test_server_get_line( &p1, line, sizeof(line) );
    ok( !!strstr( line, "GET http://example.invalid:8080/fixed " ), "got %s\n", line );

    /* 2. Loopback bypass (measured on Windows 11 (26300)): 127.0.0.1 goes direct
     *    in WinHTTP even when "<-loopback>" (WinINet) is in the bypass list. */
    proxy_test_server_reset( &p1 );
    proxy_test_server_reset( &direct );
    ok( send_simple_req( WINHTTP_ACCESS_TYPE_NAMED_PROXY, proxy_str, NULL,
                         L"127.0.0.1", direct.port, L"/loopback-direct", FALSE ), "loopback direct failed\n" );
    ok( direct.hits == 1 && p1.hits == 0, "expected loopback direct (p1=%ld direct=%ld)\n", p1.hits, direct.hits );

    proxy_test_server_reset( &p1 );
    proxy_test_server_reset( &direct );
    ok( send_simple_req( WINHTTP_ACCESS_TYPE_NAMED_PROXY, proxy_str, L"<-loopback>",
                         L"127.0.0.1", direct.port, L"/loopback-still-direct", FALSE ), "loopback <-loopback> failed\n" );
    ok( direct.hits == 1 && p1.hits == 0, "expected loopback direct even with <-loopback> (p1=%ld direct=%ld)\n",
        p1.hits, direct.hits );

    /* 3. List by protocol: http=p1;https=p2;socks=127.0.0.1:1 (default port omitted on Windows 11). */
    proxy_test_server_reset( &p1 );
    proxy_test_server_reset( &p2 );
    swprintf( proxy_str, ARRAY_SIZE(proxy_str), L"http=127.0.0.1:%d;https=127.0.0.1:%d;socks=127.0.0.1:1",
              p1.port, p2.port );
    ok( send_simple_req( WINHTTP_ACCESS_TYPE_NAMED_PROXY, proxy_str, NULL,
                         L"proto.invalid", 80, L"/phttp", FALSE ), "proto http failed\n" );
    proxy_test_server_get_line( &p1, line, sizeof(line) );
    ok( !!strstr( line, "GET http://proto.invalid/phttp " ), "got %s\n", line );
    ok( p2.hits == 0, "https proxy unexpectedly hit for http\n" );

    send_simple_req( WINHTTP_ACCESS_TYPE_NAMED_PROXY, proxy_str, NULL,
                     L"proto.invalid", 443, L"/phttps", TRUE );
    proxy_test_server_get_line( &p2, line, sizeof(line) );
    ok( !!strstr( line, "CONNECT proto.invalid:443 " ), "got %s\n", line );
    ok( p1.hits == 1, "http proxy hit count changed to %ld\n", p1.hits );

    /* 4. Unknown protocol only -> direct. */
    proxy_test_server_reset( &p1 );
    proxy_test_server_reset( &direct );
    swprintf( proxy_str, ARRAY_SIZE(proxy_str), L"socks=127.0.0.1:%d", p1.port );
    ok( send_simple_req( WINHTTP_ACCESS_TYPE_NAMED_PROXY, proxy_str, NULL,
                         L"127.0.0.1", direct.port, L"/socks-direct", FALSE ), "socks direct failed\n" );
    proxy_test_server_get_line( &direct, line, sizeof(line) );
    ok( !!strstr( line, "GET /socks-direct " ), "got %s\n", line );
    ok( p1.hits == 0, "socks proxy unexpectedly hit %ld times\n", p1.hits );

    /* 5. Scheme-prefixed plain proxy (http://...). */
    proxy_test_server_reset( &p1 );
    swprintf( proxy_str, ARRAY_SIZE(proxy_str), L"http://127.0.0.1:%d", p1.port );
    ok( send_simple_req( WINHTTP_ACCESS_TYPE_NAMED_PROXY, proxy_str, NULL,
                         L"scheme.invalid", 8080, L"/scheme", FALSE ), "scheme proxy failed\n" );
    proxy_test_server_get_line( &p1, line, sizeof(line) );
    ok( !!strstr( line, "GET http://scheme.invalid:8080/scheme " ), "got %s\n", line );

    /* 6. Bypass: mixed semicolon/space, port, wildcard, <local>. */
    swprintf( proxy_str, ARRAY_SIZE(proxy_str), L"127.0.0.1:%d", p1.port );
    proxy_test_server_reset( &p1 );
    proxy_test_server_reset( &direct );
    ok( send_simple_req( WINHTTP_ACCESS_TYPE_NAMED_PROXY, proxy_str, L"other.invalid; 127.0.0.1",
                         L"127.0.0.1", direct.port, L"/byp-sep", FALSE ), "bypass sep failed\n" );
    proxy_test_server_get_line( &direct, line, sizeof(line) );
    ok( !!strstr( line, "GET /byp-sep " ), "got %s\n", line );
    ok( p1.hits == 0, "proxy hit despite bypass\n" );

    proxy_test_server_reset( &p1 );
    proxy_test_server_reset( &direct );
    swprintf( bypass_str, ARRAY_SIZE(bypass_str), L"127.0.0.1:%d", direct.port );
    ok( send_simple_req( WINHTTP_ACCESS_TYPE_NAMED_PROXY, proxy_str, bypass_str,
                         L"127.0.0.1", direct.port, L"/byp-port", FALSE ), "bypass port match failed\n" );
    proxy_test_server_get_line( &direct, line, sizeof(line) );
    ok( !!strstr( line, "GET /byp-port " ), "got %s\n", line );
    ok( p1.hits == 0, "proxy hit despite port bypass\n" );

    proxy_test_server_reset( &p1 );
    swprintf( bypass_str, ARRAY_SIZE(bypass_str), L"portmiss.invalid:%d", direct.port == 9 ? 10 : 9 );
    ok( send_simple_req( WINHTTP_ACCESS_TYPE_NAMED_PROXY, proxy_str, bypass_str,
                         L"portmiss.invalid", direct.port, L"/byp-port-miss", FALSE ), "bypass port miss failed\n" );
    proxy_test_server_get_line( &p1, line, sizeof(line) );
    sprintf( expected, "GET http://portmiss.invalid:%d/byp-port-miss ", direct.port );
    ok( p1.hits == 1 && !!strstr( line, expected ), "expected proxy hit on port mismatch (p1=%ld line=%s)\n",
        p1.hits, line );

    proxy_test_server_reset( &p1 );
    proxy_test_server_reset( &direct );
    ok( send_simple_req( WINHTTP_ACCESS_TYPE_NAMED_PROXY, proxy_str, L"127.0.0.*",
                         L"127.0.0.1", direct.port, L"/byp-wild", FALSE ), "bypass wildcard failed\n" );
    ok( direct.hits == 1 && p1.hits == 0, "expected direct hit on wildcard (p1=%ld direct=%ld)\n",
        p1.hits, direct.hits );

    proxy_test_server_reset( &p1 );
    proxy_test_server_reset( &direct );
    ok( send_simple_req( WINHTTP_ACCESS_TYPE_NAMED_PROXY, proxy_str, L"<local>",
                         L"localhost", direct.port, L"/byp-local", FALSE ), "bypass <local> failed\n" );
    ok( direct.hits == 1 && p1.hits == 0, "expected direct hit for <local> (p1=%ld direct=%ld)\n",
        p1.hits, direct.hits );

    proxy_test_server_reset( &p1 );
    ok( send_simple_req( WINHTTP_ACCESS_TYPE_NAMED_PROXY, proxy_str, L"<local>",
                         L"dotted.invalid", direct.port, L"/byp-notlocal", FALSE ), "bypass non-local failed\n" );
    proxy_test_server_get_line( &p1, line, sizeof(line) );
    sprintf( expected, "GET http://dotted.invalid:%d/byp-notlocal ", direct.port );
    ok( p1.hits == 1 && !!strstr( line, expected ), "expected proxy hit for dotted host (p1=%ld line=%s)\n",
        p1.hits, line );

    /* 8. Two destinations through one proxy via CONNECT -> two CONNECT lines. */
    swprintf( proxy_str, ARRAY_SIZE(proxy_str), L"127.0.0.1:%d", p1.port );
    proxy_test_server_reset( &p1 );
    send_simple_req( WINHTTP_ACCESS_TYPE_NAMED_PROXY, proxy_str, NULL,
                     L"dest-a.invalid", 443, L"/a", TRUE );
    send_simple_req( WINHTTP_ACCESS_TYPE_NAMED_PROXY, proxy_str, NULL,
                     L"dest-b.invalid", 443, L"/b", TRUE );
    ok( p1.connect_hits == 2, "expected 2 CONNECT lines for two destinations, got %ld\n", p1.connect_hits );

    /* 9. CONNECT answered with 407 (status 407, headers readable, no clear-text leak,
     *    then retry with Proxy-Authorization). */
    {
        HINTERNET ses, con, req;
        DWORD status = 0, sz = sizeof(status);
        WCHAR hdr[256];
        char raw[1024];

        p1.connect_status = 407;
        proxy_test_server_reset( &p1 );
        ses = WinHttpOpen( L"winetest-407", WINHTTP_ACCESS_TYPE_NAMED_PROXY, proxy_str, NULL, 0 );
        con = WinHttpConnect( ses, L"secret.invalid", 443, 0 );
        req = WinHttpOpenRequest( con, L"GET", L"/secret-path", NULL, WINHTTP_NO_REFERER,
                                  WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE );
        ok( WinHttpSendRequest( req, L"Authorization: Bearer origin-secret\r\nCookie: sid=topsecret\r\n",
                                -1, NULL, 0, 0, 0 ), "CONNECT 407 SendRequest failed (%lu)\n", GetLastError() );
        ok( WinHttpReceiveResponse( req, NULL ), "CONNECT 407 ReceiveResponse failed (%lu)\n", GetLastError() );
        ok( WinHttpQueryHeaders( req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                 NULL, &status, &sz, NULL ) && status == 407,
            "expected status 407, got %lu\n", status );
        sz = sizeof(hdr);
        hdr[0] = 0;
        ok( WinHttpQueryHeaders( req, WINHTTP_QUERY_PROXY_AUTHENTICATE, NULL, hdr, &sz, NULL ) &&
            wcsstr( hdr, L"Basic" ), "expected Proxy-Authenticate Basic, got %s\n", debugstr_w(hdr) );
        {
            char body[64];
            DWORD rbytes = 0;
            BOOL rret;
            memset( body, 0, sizeof(body) );
            SetLastError( 0xdeadbeef );
            rret = WinHttpReadData( req, body, sizeof(body) - 1, &rbytes );
            ok( rret && !rbytes, "CONNECT 407 body: ret %d, err %lu, %lu bytes\n", rret, GetLastError(), rbytes );
        }
        proxy_test_server_get_raw( &p1, raw, sizeof(raw) );
        ok( !!strstr( raw, "CONNECT secret.invalid:443 " ), "missing CONNECT in %s\n", raw );
        ok( !strstr( raw, "/secret-path" ) && !strstr( raw, "origin-secret" ) && !strstr( raw, "topsecret" ),
            "origin secret leaked in CONNECT: %s\n", raw );

        /* Set proxy creds and resend: Proxy-Authorization must be sent, still no origin secrets. */
        ok( WinHttpSetCredentials( req, WINHTTP_AUTH_TARGET_PROXY, WINHTTP_AUTH_SCHEME_BASIC,
                                   L"u", L"p", NULL ), "SetCredentials failed\n" );
        proxy_test_server_reset( &p1 );
        ok( WinHttpSendRequest( req, NULL, 0, NULL, 0, 0, 0 ), "CONNECT 407 retry SendRequest failed\n" );
        proxy_test_server_get_raw( &p1, raw, sizeof(raw) );
        ok( !!strstr( raw, "Proxy-Authorization: Basic dTpw" ),
            "missing Proxy-Authorization in retry CONNECT: %s\n", raw );
        ok( !strstr( raw, "origin-secret" ) && !strstr( raw, "topsecret" ),
            "origin secret leaked in retry CONNECT: %s\n", raw );
        /* C2: WebSocket upgrade after refused CONNECT must fail cleanly. */
        {
            HINTERNET ws;
            SetLastError( 0xdeadbeef );
            ws = WinHttpWebSocketCompleteUpgrade( req, 0 );
            ok( !ws && GetLastError() == ERROR_WINHTTP_INCORRECT_HANDLE_STATE,
                "WebSocket upgrade after refused CONNECT: ws=%p err=%lu\n", ws, GetLastError() );
        }
        WinHttpCloseHandle( req );
        WinHttpCloseHandle( con );
        WinHttpCloseHandle( ses );
        p1.connect_status = 0;
    }

    /* 9b. C2/C4: HTTPS POST with body through proxy returning 407 (without and with creds) and 502. */
    {
        static const char body[] = "post-body-secret";
        HINTERNET ses, con, req;
        DWORD status = 0, sz = sizeof(status), written = 0;
        BOOL wret;
        char raw[1024];

        p1.connect_status = 407;
        proxy_test_server_reset( &p1 );
        ses = WinHttpOpen( L"winetest-post-407", WINHTTP_ACCESS_TYPE_NAMED_PROXY, proxy_str, NULL, 0 );
        con = WinHttpConnect( ses, L"post407.invalid", 443, 0 );
        req = WinHttpOpenRequest( con, L"POST", L"/upload", NULL, WINHTTP_NO_REFERER,
                                  WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE );
        ok( WinHttpSendRequest( req, NULL, 0, NULL, 0, sizeof(body) - 1, 0 ),
            "POST 407 SendRequest failed (%lu)\n", GetLastError() );
        written = 0xdeadbeef;
        SetLastError( 0xdeadbeef );
        wret = WinHttpWriteData( req, body, sizeof(body) - 1, &written );
        ok( wret && written == sizeof(body) - 1, "POST 407 WriteData: ret=%d err=%lu written=%lu\n",
            wret, GetLastError(), written );
        ok( WinHttpReceiveResponse( req, NULL ), "POST 407 ReceiveResponse failed (%lu)\n", GetLastError() );
        ok( WinHttpQueryHeaders( req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                 NULL, &status, &sz, NULL ) && status == 407,
            "POST 407 expected status 407, got %lu\n", status );
        proxy_test_server_get_raw( &p1, raw, sizeof(raw) );
        ok( !strstr( raw, "post-body-secret" ) && !strstr( raw, "/upload" ),
            "POST 407 leaked body/path in clear: %s\n", raw );

        /* Retry with proxy credentials: second CONNECT has Proxy-Authorization, still no body in clear. */
        ok( WinHttpSetCredentials( req, WINHTTP_AUTH_TARGET_PROXY, WINHTTP_AUTH_SCHEME_BASIC,
                                   L"u", L"p", NULL ), "POST 407 SetCredentials failed\n" );
        proxy_test_server_reset( &p1 );
        ok( WinHttpSendRequest( req, NULL, 0, (void *)body, sizeof(body) - 1, sizeof(body) - 1, 0 ),
            "POST 407 retry SendRequest failed (%lu)\n", GetLastError() );
        proxy_test_server_get_raw( &p1, raw, sizeof(raw) );
        ok( !!strstr( raw, "Proxy-Authorization: Basic dTpw" ),
            "POST 407 retry missing Proxy-Authorization: %s\n", raw );
        ok( !strstr( raw, "post-body-secret" ), "POST 407 retry leaked body: %s\n", raw );
        WinHttpCloseHandle( req );
        WinHttpCloseHandle( con );
        WinHttpCloseHandle( ses );

        p1.connect_status = 502;
        proxy_test_server_reset( &p1 );
        ses = WinHttpOpen( L"winetest-post-502", WINHTTP_ACCESS_TYPE_NAMED_PROXY, proxy_str, NULL, 0 );
        con = WinHttpConnect( ses, L"post502.invalid", 443, 0 );
        req = WinHttpOpenRequest( con, L"POST", L"/upload502", NULL, WINHTTP_NO_REFERER,
                                  WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE );
        ok( WinHttpSendRequest( req, NULL, 0, NULL, 0, sizeof(body) - 1, 0 ),
            "POST 502 SendRequest failed (%lu)\n", GetLastError() );
        written = 0xdeadbeef;
        SetLastError( 0xdeadbeef );
        wret = WinHttpWriteData( req, body, sizeof(body) - 1, &written );
        ok( wret && written == sizeof(body) - 1, "POST 502 WriteData: ret=%d err=%lu written=%lu\n",
            wret, GetLastError(), written );
        ok( WinHttpReceiveResponse( req, NULL ), "POST 502 ReceiveResponse failed (%lu)\n", GetLastError() );
        status = 0; sz = sizeof(status);
        ok( WinHttpQueryHeaders( req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                 NULL, &status, &sz, NULL ) && status == 502,
            "POST 502 expected status 502, got %lu\n", status );
        proxy_test_server_get_raw( &p1, raw, sizeof(raw) );
        ok( !strstr( raw, "post-body-secret" ) && !strstr( raw, "/upload502" ),
            "POST 502 leaked body/path in clear: %s\n", raw );
        WinHttpCloseHandle( req );
        WinHttpCloseHandle( con );
        WinHttpCloseHandle( ses );
        p1.connect_status = 0;
    }

    /* 9c. C2: a 101 answer to CONNECT is an error in ours at once; SendRequest succeeds on Windows 11 (26300). */
    {
        HINTERNET ses, con, req;
        BOOL sret;

        p1.connect_status = 101;
        proxy_test_server_reset( &p1 );
        ses = WinHttpOpen( L"winetest-101", WINHTTP_ACCESS_TYPE_NAMED_PROXY, proxy_str, NULL, 0 );
        con = WinHttpConnect( ses, L"proto101.invalid", 443, 0 );
        req = WinHttpOpenRequest( con, L"GET", L"/x", NULL, WINHTTP_NO_REFERER,
                                  WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE );
        SetLastError( 0xdeadbeef );
        sret = WinHttpSendRequest( req, NULL, 0, NULL, 0, 0, 0 );
        ok( (!sret && GetLastError() == ERROR_WINHTTP_INVALID_SERVER_RESPONSE) || broken(sret),
            "CONNECT 101: ret=%d err=%lu\n", sret, GetLastError() );
        WinHttpCloseHandle( req );
        WinHttpCloseHandle( con );
        WinHttpCloseHandle( ses );
        p1.connect_status = 0;
    }

    /* 9d. C3: proxy credentials must NOT be sent to a direct origin, only to a plain-HTTP proxy;
     *     a 407 from an origin is passed through without using proxy credentials. */
    {
        HINTERNET ses, con, req;
        DWORD status = 0, sz = sizeof(status);
        char raw[1024];

        proxy_test_server_reset( &direct );
        ses = WinHttpOpen( L"winetest-c3-direct", WINHTTP_ACCESS_TYPE_NAMED_PROXY, proxy_str, NULL, 0 );
        con = WinHttpConnect( ses, L"127.0.0.1", direct.port, 0 );
        req = WinHttpOpenRequest( con, L"GET", L"/origin-407", NULL, WINHTTP_NO_REFERER,
                                  WINHTTP_DEFAULT_ACCEPT_TYPES, 0 );
        ok( WinHttpSetCredentials( req, WINHTTP_AUTH_TARGET_PROXY, WINHTTP_AUTH_SCHEME_BASIC,
                                   L"u", L"p", NULL ), "SetCredentials failed\n" );
        ok( WinHttpSendRequest( req, NULL, 0, NULL, 0, 0, 0 ) && WinHttpReceiveResponse( req, NULL ),
            "direct origin-407 failed (%lu)\n", GetLastError() );
        ok( WinHttpQueryHeaders( req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                 NULL, &status, &sz, NULL ) && status == 407,
            "expected origin status 407, got %lu\n", status );
        ok( direct.hits == 1, "expected 1 direct hit (no proxy-auth retry), got %ld\n", direct.hits );
        proxy_test_server_get_raw( &direct, raw, sizeof(raw) );
        ok( !strstr( raw, "Proxy-Authorization" ), "Proxy-Authorization leaked to direct origin: %s\n", raw );
        WinHttpCloseHandle( req );
        WinHttpCloseHandle( con );
        WinHttpCloseHandle( ses );

        /* Plain HTTP through proxy DOES receive Proxy-Authorization. */
        proxy_test_server_reset( &p1 );
        ses = WinHttpOpen( L"winetest-c3-plain", WINHTTP_ACCESS_TYPE_NAMED_PROXY, proxy_str, NULL, 0 );
        con = WinHttpConnect( ses, L"plain.invalid", 80, 0 );
        req = WinHttpOpenRequest( con, L"GET", L"/p", NULL, WINHTTP_NO_REFERER,
                                  WINHTTP_DEFAULT_ACCEPT_TYPES, 0 );
        ok( WinHttpSetCredentials( req, WINHTTP_AUTH_TARGET_PROXY, WINHTTP_AUTH_SCHEME_BASIC,
                                   L"u", L"p", NULL ), "SetCredentials failed\n" );
        ok( WinHttpSendRequest( req, NULL, 0, NULL, 0, 0, 0 ) && WinHttpReceiveResponse( req, NULL ),
            "plain proxy auth failed (%lu)\n", GetLastError() );
        proxy_test_server_get_raw( &p1, raw, sizeof(raw) );
        ok( !!strstr( raw, "Proxy-Authorization: Basic dTpw" ),
            "plain proxy missing Proxy-Authorization: %s\n", raw );
        WinHttpCloseHandle( req );
        WinHttpCloseHandle( con );
        WinHttpCloseHandle( ses );
    }

    /* 9e. C6: PAC script larger than 1 MB is rejected. */
    {
        HINTERNET ses = WinHttpOpen( L"winetest-huge-pac", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0 );
        WCHAR huge_url[128];
        WINHTTP_AUTOPROXY_OPTIONS opts = {0};
        WINHTTP_PROXY_INFO info = {0};
        BOOL pret;

        swprintf( huge_url, ARRAY_SIZE(huge_url), L"http://127.0.0.1:%d/huge.pac", p2.port );
        opts.dwFlags = WINHTTP_AUTOPROXY_CONFIG_URL;
        opts.lpszAutoConfigUrl = huge_url;
        SetLastError( 0xdeadbeef );
        pret = WinHttpGetProxyForUrl( ses, L"http://huge.invalid/", &opts, &info );
        ok( !pret, "PAC script > 1 MB should fail\n" );
        if (pret) { GlobalFree( info.lpszProxy ); GlobalFree( info.lpszProxyBypass ); }
        WinHttpCloseHandle( ses );
    }

    /* 9f. C7: PAC download deadline enforced across hang, slow header, and slow body (in parallel). */
    {
        struct deadline_srv ds[3];
        struct deadline_cli dc[3];
        HANDLE st[3], ct[3];
        int i;

        for (i = 0; i < 3; i++)
        {
            struct sockaddr_in sa;
            int len = sizeof(sa);
            memset( &ds[i], 0, sizeof(ds[i]) );
            ds[i].mode = i;
            ds[i].listen_sock = socket( AF_INET, SOCK_STREAM, 0 );
            memset( &sa, 0, sizeof(sa) );
            sa.sin_family = AF_INET;
            sa.sin_addr.s_addr = htonl( INADDR_LOOPBACK );
            bind( ds[i].listen_sock, (struct sockaddr *)&sa, sizeof(sa) );
            getsockname( ds[i].listen_sock, (struct sockaddr *)&sa, &len );
            ds[i].port = ntohs( sa.sin_port );
            listen( ds[i].listen_sock, 4 );
            memset( &dc[i], 0, sizeof(dc[i]) );
            swprintf( dc[i].url, ARRAY_SIZE(dc[i].url), L"http://127.0.0.1:%d/deadline_%d.pac", ds[i].port, i );
            st[i] = CreateThread( NULL, 0, deadline_server_thread, &ds[i], 0, NULL );
        }
        for (i = 0; i < 3; i++)
            ct[i] = CreateThread( NULL, 0, deadline_client_thread, &dc[i], 0, NULL );
        WaitForMultipleObjects( 3, ct, TRUE, 90000 );
        for (i = 0; i < 3; i++)
            InterlockedExchange( &ds[i].stop, 1 );
        WaitForMultipleObjects( 3, st, TRUE, 10000 );
        for (i = 0; i < 3; i++)
        {
            CloseHandle( ct[i] );
            CloseHandle( st[i] );
            closesocket( ds[i].listen_sock );
            ok( !dc[i].ret, "C7 mode %d: expected failure\n", i );
            /* 30 s on Windows 11 (26300) */
            ok( dc[i].elapsed <= 15000 || broken( TRUE ), "C7 mode %d: took %I64u ms (> 15000 ms)\n", i, dc[i].elapsed );
        }
    }

    /* 9g. S9: POST with body, answer 401, then same handle sent again without body -> no body arrives
     *     (also checks 307 recursive resend does not read old request->optional). */
    {
        struct s9_srv s9;
        HANDLE sthread;
        BOOL ret;
        HINTERNET ses, con, req;
        char body[] = "secret-s9-body";
        DWORD status = 0, sz = sizeof(status);
        struct sockaddr_in sa;
        int len = sizeof(sa);

        memset( &s9, 0, sizeof(s9) );
        s9.listen_sock = socket( AF_INET, SOCK_STREAM, 0 );
        memset( &sa, 0, sizeof(sa) );
        sa.sin_family = AF_INET;
        sa.sin_addr.s_addr = htonl( INADDR_LOOPBACK );
        bind( s9.listen_sock, (struct sockaddr *)&sa, sizeof(sa) );
        getsockname( s9.listen_sock, (struct sockaddr *)&sa, &len );
        s9.port = ntohs( sa.sin_port );
        listen( s9.listen_sock, 4 );
        sthread = CreateThread( NULL, 0, s9_server_thread, &s9, 0, NULL );

        ses = WinHttpOpen( L"winetest-s9", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0 );
        con = WinHttpConnect( ses, L"127.0.0.1", s9.port, 0 );
        req = WinHttpOpenRequest( con, L"POST", L"/s9", NULL, WINHTTP_NO_REFERER,
                                  WINHTTP_DEFAULT_ACCEPT_TYPES, 0 );
        ok( WinHttpSendRequest( req, NULL, 0, body, sizeof(body) - 1, sizeof(body) - 1, 0 ) &&
            WinHttpReceiveResponse( req, NULL ), "S9 req 1 failed (%lu)\n", GetLastError() );
        ok( WinHttpQueryHeaders( req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                 NULL, &status, &sz, NULL ) && status == 401,
            "S9 req 1 expected 401, got %lu\n", status );
        /* Overwrite caller's old buffer to catch any stale request->optional read. */
        memset( body, 'X', sizeof(body) - 1 );
        ret = WinHttpSendRequest( req, NULL, 0, NULL, 0, 0, 0 ) && WinHttpReceiveResponse( req, NULL );
        /* Windows 11 (26300) leaves the repeat after 307 to the program */
        ok( ret || broken( GetLastError() == ERROR_WINHTTP_RESEND_REQUEST ), "S9 req 2 failed (%lu)\n", GetLastError() );
        if (ret)
        {
            status = 0; sz = sizeof(status);
            ok( WinHttpQueryHeaders( req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                     NULL, &status, &sz, NULL ) && status == 200,
                "S9 req 2 expected 200, got %lu\n", status );
        }

        WinHttpCloseHandle( req );
        WinHttpCloseHandle( con );
        WinHttpCloseHandle( ses );
        InterlockedExchange( &s9.stop, 1 );
        WaitForSingleObject( sthread, 5000 );
        CloseHandle( sthread );
        closesocket( s9.listen_sock );

        ok( s9.req_count == (ret ? 3 : 2), "S9 expected 3 requests, got %ld\n", s9.req_count );
        ok( !strcmp( s9.body1, "secret-s9-body" ), "S9 req 1 body mismatch: %s\n", s9.body1 );
        ok( s9.body2_len == 0, "S9 req 2 unexpectedly sent %d body bytes\n", s9.body2_len );
        ok( s9.body3_len == 0, "S9 req 3 (redirect repeat) unexpectedly sent %d body bytes\n", s9.body3_len );
    }

    /* 10. CONNECT answered with 502 -> measured on Windows 11 (26300): SendRequest
     *     and ReceiveResponse succeed, exposing status 502, with no clear-text leak. */
    {
        HINTERNET ses, con, req;
        DWORD status = 0, sz = sizeof(status), rbytes = 0;
        WCHAR rawhdrs[512];
        char raw[1024], body[64];
        BOOL sret, rret, rdret;

        p1.connect_status = 502;
        proxy_test_server_reset( &p1 );
        ses = WinHttpOpen( L"winetest-502", WINHTTP_ACCESS_TYPE_NAMED_PROXY, proxy_str, NULL, 0 );
        con = WinHttpConnect( ses, L"secret502.invalid", 443, 0 );
        req = WinHttpOpenRequest( con, L"GET", L"/secret-path-502", NULL, WINHTTP_NO_REFERER,
                                  WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE );
        SetLastError( 0xdeadbeef );
        sret = WinHttpSendRequest( req, L"Authorization: Bearer origin-502\r\nCookie: sid=502secret\r\n",
                                   -1, NULL, 0, 0, 0 );
        ok( sret, "CONNECT 502 SendRequest failed (%lu)\n", GetLastError() );
        SetLastError( 0xdeadbeef );
        rret = WinHttpReceiveResponse( req, NULL );
        ok( rret, "CONNECT 502 ReceiveResponse failed (%lu)\n", GetLastError() );
        ok( WinHttpQueryHeaders( req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                 NULL, &status, &sz, NULL ) && status == 502,
            "expected status 502, got %lu\n", status );
        sz = sizeof(rawhdrs);
        rawhdrs[0] = 0;
        WinHttpQueryHeaders( req, WINHTTP_QUERY_RAW_HEADERS_CRLF, NULL, rawhdrs, &sz, NULL );
        memset( body, 0, sizeof(body) );
        SetLastError( 0xdeadbeef );
        rdret = WinHttpReadData( req, body, sizeof(body) - 1, &rbytes );
        ok( rdret && !rbytes, "CONNECT 502 body: ret %d, err %lu, %lu bytes\n", rdret, GetLastError(), rbytes );
        proxy_test_server_get_raw( &p1, raw, sizeof(raw) );
        ok( !strstr( raw, "/secret-path-502" ) && !strstr( raw, "origin-502" ) && !strstr( raw, "502secret" ),
            "origin secret leaked in 502 CONNECT: %s\n", raw );
        WinHttpCloseHandle( req );
        WinHttpCloseHandle( con );
        WinHttpCloseHandle( ses );
        p1.connect_status = 0;
    }

    /* 10b. CONNECT answered with a redirect and a cookie: an error, and the cookie is not the origin's (Windows 11 (26300)). */
    {
        HINTERNET ses, con, req;
        char raw[1024], body[64];
        DWORD rbytes = 0;
        BOOL ret;

        p1.connect_status = 302;
        proxy_test_server_reset( &p1 );
        ses = WinHttpOpen( L"winetest-302", WINHTTP_ACCESS_TYPE_NAMED_PROXY, proxy_str, NULL, 0 );
        con = WinHttpConnect( ses, L"secret302.invalid", 443, 0 );
        req = WinHttpOpenRequest( con, L"GET", L"/", NULL, WINHTTP_NO_REFERER,
                                  WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE );
        ret = WinHttpSendRequest( req, NULL, 0, NULL, 0, 0, 0 );
        ok( ret, "CONNECT 302 SendRequest failed (%lu)\n", GetLastError() );
        ret = WinHttpReceiveResponse( req, NULL );
        ok( !ret && GetLastError() == ERROR_WINHTTP_INVALID_SERVER_RESPONSE,
            "CONNECT 302 ReceiveResponse: ret %d, err %lu\n", ret, GetLastError() );
        ret = WinHttpReadData( req, body, sizeof(body), &rbytes );
        ok( !ret && GetLastError() == ERROR_WINHTTP_INCORRECT_HANDLE_STATE,
            "CONNECT 302 body: ret %d, err %lu, %lu bytes\n", ret, GetLastError(), rbytes );
        proxy_test_server_get_raw( &p1, raw, sizeof(raw) );
        ok( p1.hits == 1 && !strstr( raw, "from-the-proxy" ), "the proxy's redirect was followed: %ld hits, %s\n", p1.hits, raw );
        WinHttpCloseHandle( req );
        WinHttpCloseHandle( con );

        p1.connect_status = 0;
        proxy_test_server_reset( &p1 );
        con = WinHttpConnect( ses, L"secret302.invalid", 80, 0 );
        req = WinHttpOpenRequest( con, L"GET", L"/cookie", NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0 );
        ret = WinHttpSendRequest( req, NULL, 0, NULL, 0, 0, 0 ) && WinHttpReceiveResponse( req, NULL );
        ok( ret, "request after CONNECT 302 failed (%lu)\n", GetLastError() );
        proxy_test_server_get_raw( &p1, raw, sizeof(raw) );
        ok( !!strstr( raw, "/cookie" ) && !strstr( raw, "proxycookie" ), "the proxy's cookie was stored: %s\n", raw );
        WinHttpCloseHandle( req );
        WinHttpCloseHandle( con );
        WinHttpCloseHandle( ses );
    }

    /* 11. Plain HTTP to two destinations over one kept proxy connection. */
    {
        HINTERNET ses, con, req;
        char buf[64];
        DWORD read;

        p1.keep_alive = TRUE;
        proxy_test_server_reset( &p1 );
        ses = WinHttpOpen( L"winetest-ka", WINHTTP_ACCESS_TYPE_NAMED_PROXY, proxy_str, NULL, 0 );
        con = WinHttpConnect( ses, L"ka-one.invalid", 80, 0 );
        req = WinHttpOpenRequest( con, L"GET", L"/ka1", NULL, WINHTTP_NO_REFERER,
                                  WINHTTP_DEFAULT_ACCEPT_TYPES, 0 );
        ok( WinHttpSendRequest( req, NULL, 0, NULL, 0, 0, 0 ) && WinHttpReceiveResponse( req, NULL ),
            "keep-alive proxy req 1 failed\n" );
        read = 0;
        WinHttpReadData( req, buf, sizeof(buf), &read );
        ok( read == 2, "keep-alive req 1 body read=%lu\n", read );
        WinHttpCloseHandle( req );
        WinHttpCloseHandle( con );
        con = WinHttpConnect( ses, L"ka-two.invalid", 80, 0 );
        req = WinHttpOpenRequest( con, L"GET", L"/ka2", NULL, WINHTTP_NO_REFERER,
                                  WINHTTP_DEFAULT_ACCEPT_TYPES, 0 );
        ok( WinHttpSendRequest( req, NULL, 0, NULL, 0, 0, 0 ) && WinHttpReceiveResponse( req, NULL ),
            "keep-alive proxy req 2 failed\n" );
        read = 0;
        WinHttpReadData( req, buf, sizeof(buf), &read );
        ok( read == 2, "keep-alive req 2 body read=%lu\n", read );
        WinHttpCloseHandle( req );
        WinHttpCloseHandle( con );
        WinHttpCloseHandle( ses );
        ok( p1.hits == 2, "expected 2 keep-alive proxy hits, got %ld\n", p1.hits );
        ok( p1.accept_count == 1, "expected 1 reused TCP connection, got %ld accepts\n", p1.accept_count );
        p1.keep_alive = FALSE;
    }

    /* 12. Two threads running two different PAC scripts concurrently. */
    {
        WCHAR url_a[128], url_b[128], exp_a[64], exp_b[64];
        struct pac_race_arg ra = {0}, rb = {0};
        HINTERNET probe_ses = WinHttpOpen( L"winetest-race-probe", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0 );
        WINHTTP_AUTOPROXY_OPTIONS opts = {0};
        WINHTTP_PROXY_INFO info = {0};
        BOOL can_pac;

        p2.pac_proxy_port = p1.port;
        p2.pac_proxy_port2 = p2.port;
        swprintf( url_a, ARRAY_SIZE(url_a), L"http://127.0.0.1:%d/pac_thread_a.pac", p2.port );
        swprintf( url_b, ARRAY_SIZE(url_b), L"http://127.0.0.1:%d/pac_thread_b.pac", p2.port );
        swprintf( exp_a, ARRAY_SIZE(exp_a), L"127.0.0.1:%d", p1.port );
        swprintf( exp_b, ARRAY_SIZE(exp_b), L"127.0.0.1:%d", p2.port );
        opts.dwFlags = WINHTTP_AUTOPROXY_CONFIG_URL;
        opts.lpszAutoConfigUrl = url_a;
        can_pac = probe_ses && WinHttpGetProxyForUrl( probe_ses, L"http://race.invalid/p", &opts, &info );
        if (can_pac)
        {
            GlobalFree( info.lpszProxy );
            GlobalFree( info.lpszProxyBypass );
        }
        if (probe_ses) WinHttpCloseHandle( probe_ses );

        if (!can_pac)
            skip( "jsproxy cannot execute concurrent PAC test here.\n" );
        else
        {
            HANDLE th[2];
            ra.pac_url = url_a;
            ra.expected_proxy = exp_a;
            rb.pac_url = url_b;
            rb.expected_proxy = exp_b;
            th[0] = CreateThread( NULL, 0, pac_race_thread, &ra, 0, NULL );
            th[1] = CreateThread( NULL, 0, pac_race_thread, &rb, 0, NULL );
            WaitForMultipleObjects( 2, th, TRUE, 15000 );
            CloseHandle( th[0] );
            CloseHandle( th[1] );
            ok( ra.ok_count == 8 && ra.mismatches == 0,
                "PAC thread A: ok=%ld mismatches=%ld\n", ra.ok_count, ra.mismatches );
            ok( rb.ok_count == 8 && rb.mismatches == 0,
                "PAC thread B: ok=%ld mismatches=%ld\n", rb.ok_count, rb.mismatches );
        }
    }

    /* 7. AUTOMATIC_PROXY tests that write HKCU\...\DefaultConnectionSettings. */
    is_wine = !!GetProcAddress( GetModuleHandleA( "ntdll.dll" ), "wine_get_version" );
    if (!is_wine && !winetest_interactive)
    {
        skip( "Skipping AUTOMATIC_PROXY HKCU tests on Windows without WINETEST_INTERACTIVE.\n" );
        goto done;
    }

    if (!RegOpenKeyExW( HKEY_CURRENT_USER, ConnectionsW, 0, KEY_READ, &key ))
    {
        if (!RegQueryValueExW( key, DefaultConnectionSettingsW, NULL, &saved_type, NULL, &saved_len ) && saved_len)
        {
            saved = malloc( saved_len );
            if (saved && !RegQueryValueExW( key, DefaultConnectionSettingsW, NULL, &saved_type, saved, &saved_len ))
                had_saved = TRUE;
        }
        RegCloseKey( key );
    }

    /* 7a. Fixed proxy via HKCU. */
    {
        char proxyA[64], listA[128], bypassA[64];
        sprintf( proxyA, "127.0.0.1:%d", p1.port );
        write_ie_proxy_settings( 2 /* PROXY_TYPE_PROXY */, proxyA, NULL, NULL );
        proxy_test_server_reset( &p1 );
        ok( send_simple_req( WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, NULL, NULL,
                             L"auto.invalid", 8080, L"/auto-fixed", FALSE ), "auto fixed failed\n" );
        proxy_test_server_get_line( &p1, line, sizeof(line) );
        ok( !!strstr( line, "GET http://auto.invalid:8080/auto-fixed " ), "got %s\n", line );

        /* 7b. Protocol list via HKCU. */
        sprintf( listA, "http=127.0.0.1:%d;https=127.0.0.1:%d;socks=127.0.0.1:1", p1.port, p2.port );
        write_ie_proxy_settings( 2, listA, NULL, NULL );
        proxy_test_server_reset( &p1 );
        proxy_test_server_reset( &p2 );
        ok( send_simple_req( WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, NULL, NULL,
                             L"autoproto.invalid", 80, L"/auto-http", FALSE ), "auto proto http failed\n" );
        proxy_test_server_get_line( &p1, line, sizeof(line) );
        ok( !!strstr( line, "GET http://autoproto.invalid/auto-http " ), "got %s\n", line );
        send_simple_req( WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, NULL, NULL,
                         L"autoproto.invalid", 443, L"/auto-https", TRUE );
        proxy_test_server_get_line( &p2, line, sizeof(line) );
        ok( !!strstr( line, "CONNECT autoproto.invalid:443 " ), "got %s\n", line );

        /* 7c. Bypass & <local> via HKCU. */
        sprintf( bypassA, "other.invalid; 127.0.0.1:%d", direct.port );
        write_ie_proxy_settings( 2, proxyA, bypassA, NULL );
        proxy_test_server_reset( &p1 );
        proxy_test_server_reset( &direct );
        ok( send_simple_req( WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, NULL, NULL,
                             L"127.0.0.1", direct.port, L"/auto-byp", FALSE ), "auto bypass failed\n" );
        ok( direct.hits == 1 && p1.hits == 0, "expected direct hit (p1=%ld direct=%ld)\n", p1.hits, direct.hits );

        write_ie_proxy_settings( 2, proxyA, "<local>", NULL );
        proxy_test_server_reset( &p1 );
        proxy_test_server_reset( &direct );
        ok( send_simple_req( WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, NULL, NULL,
                             L"localhost", direct.port, L"/auto-local", FALSE ), "auto <local> failed\n" );
        ok( direct.hits == 1 && p1.hits == 0, "expected direct hit for <local>\n" );

        /* 7d. PAC script served by p2 (skip if jsproxy cannot run it). */
        sprintf( pac_urlA, "http://127.0.0.1:%d/auto_routing.pac", p2.port );
        swprintf( pac_urlW, ARRAY_SIZE(pac_urlW), L"http://127.0.0.1:%d/auto_routing.pac", p2.port );
        {
            HINTERNET probe_ses = WinHttpOpen( L"winetest-probe", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0 );
            WINHTTP_AUTOPROXY_OPTIONS opts = {0};
            WINHTTP_PROXY_INFO info = {0};
            BOOL can_pac;

            opts.dwFlags = WINHTTP_AUTOPROXY_CONFIG_URL;
            opts.lpszAutoConfigUrl = pac_urlW;
            can_pac = probe_ses && WinHttpGetProxyForUrl( probe_ses, L"http://pac.invalid/probe", &opts, &info );
            if (can_pac)
            {
                GlobalFree( info.lpszProxy );
                GlobalFree( info.lpszProxyBypass );
            }
            if (probe_ses) WinHttpCloseHandle( probe_ses );

            if (!can_pac)
            {
                skip( "jsproxy cannot execute PAC script here, skipping AUTOMATIC_PROXY PAC test.\n" );
            }
            else
            {
                HINTERNET ses, con, req;
                p2.pac_hits = 0;
                write_ie_proxy_settings( 4 /* PROXY_USE_PAC_SCRIPT */, NULL, NULL, pac_urlA );
                proxy_test_server_reset( &p1 );
                ses = WinHttpOpen( L"winetest-pac", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, NULL, NULL, 0 );
                ok( ses != NULL, "WinHttpOpen AUTOMATIC_PROXY failed\n" );
                con = WinHttpConnect( ses, L"pac.invalid", 80, 0 );
                req = WinHttpOpenRequest( con, L"GET", L"/one", NULL, WINHTTP_NO_REFERER,
                                          WINHTTP_DEFAULT_ACCEPT_TYPES, 0 );
                ok( WinHttpSendRequest( req, NULL, 0, NULL, 0, 0, 0 ) && WinHttpReceiveResponse( req, NULL ),
                    "PAC req 1 failed\n" );
                WinHttpCloseHandle( req );
                req = WinHttpOpenRequest( con, L"GET", L"/two", NULL, WINHTTP_NO_REFERER,
                                          WINHTTP_DEFAULT_ACCEPT_TYPES, 0 );
                ok( WinHttpSendRequest( req, NULL, 0, NULL, 0, 0, 0 ) && WinHttpReceiveResponse( req, NULL ),
                    "PAC req 2 failed\n" );
                WinHttpCloseHandle( req );
                WinHttpCloseHandle( con );
                WinHttpCloseHandle( ses );
                ok( p1.hits == 2, "expected 2 proxied PAC requests, got %ld\n", p1.hits );
                ok( p2.pac_hits == 0, "expected global cache reuse, got %ld fetches\n", p2.pac_hits );
            }
        }

        /* 7e. Failing PAC script -> failure cached across sessions (S2/S3), non-loopback host (C5). */
        {
            HINTERNET ses, con, req;
            sprintf( pac_urlA, "http://127.0.0.1:%d/missing_routing.pac", p2.port );
            p2.missing_pac_hits = 0;
            write_ie_proxy_settings( 4, NULL, NULL, pac_urlA );
            ses = WinHttpOpen( L"winetest-pac-fail", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, NULL, NULL, 0 );
            con = WinHttpConnect( ses, L"pacfail.invalid", 80, 0 );
            req = WinHttpOpenRequest( con, L"GET", L"/pac-fail-1", NULL, WINHTTP_NO_REFERER,
                                      WINHTTP_DEFAULT_ACCEPT_TYPES, 0 );
            WinHttpSendRequest( req, NULL, 0, NULL, 0, 0, 0 );
            WinHttpCloseHandle( req );
            req = WinHttpOpenRequest( con, L"GET", L"/pac-fail-2", NULL, WINHTTP_NO_REFERER,
                                      WINHTTP_DEFAULT_ACCEPT_TYPES, 0 );
            WinHttpSendRequest( req, NULL, 0, NULL, 0, 0, 0 );
            WinHttpCloseHandle( req );
            WinHttpCloseHandle( con );
            WinHttpCloseHandle( ses );
            ok( p2.missing_pac_hits == 1, "expected 1 missing PAC fetch, got %ld\n", p2.missing_pac_hits );
        }

        /* 7e2. C5: HTTPS URL passed to PAC script must NOT contain path or query. */
        {
            HINTERNET probe_ses = WinHttpOpen( L"winetest-priv-probe", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0 );
            WINHTTP_AUTOPROXY_OPTIONS opts = {0};
            WINHTTP_PROXY_INFO info = {0};
            BOOL can_pac;

            p2.dead_port = get_dead_port();
            p2.pac_proxy_port = p1.port;
            swprintf( pac_urlW, ARRAY_SIZE(pac_urlW), L"http://127.0.0.1:%d/privacy.pac", p2.port );
            opts.dwFlags = WINHTTP_AUTOPROXY_CONFIG_URL;
            opts.lpszAutoConfigUrl = pac_urlW;
            can_pac = probe_ses && WinHttpGetProxyForUrl( probe_ses, L"https://priv.invalid/", &opts, &info );
            if (can_pac) { GlobalFree( info.lpszProxy ); GlobalFree( info.lpszProxyBypass ); }
            if (probe_ses) WinHttpCloseHandle( probe_ses );

            if (!can_pac)
                skip( "jsproxy cannot execute privacy PAC test here.\n" );
            else
            {
                HINTERNET ses, con, req;
                sprintf( pac_urlA, "http://127.0.0.1:%d/privacy.pac", p2.port );
                write_ie_proxy_settings( 4, NULL, NULL, pac_urlA );
                proxy_test_server_reset( &p1 );
                ses = WinHttpOpen( L"winetest-priv", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, NULL, NULL, 0 );
                con = WinHttpConnect( ses, L"priv.invalid", 443, 0 );
                req = WinHttpOpenRequest( con, L"GET", L"/secret/path?tok=123", NULL, WINHTTP_NO_REFERER,
                                          WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE );
                WinHttpSendRequest( req, NULL, 0, NULL, 0, 0, 0 );
                WinHttpCloseHandle( req );
                WinHttpCloseHandle( con );
                WinHttpCloseHandle( ses );
                ok( p1.connect_hits == 1, "C5: PAC saw path/query in HTTPS url (connect_hits=%ld)\n", p1.connect_hits );
            }
        }

        /* 7f. No stored IE settings -> fast fallback to DEFAULT_PROXY (direct if unset). */
        delete_ie_proxy_settings();
        proxy_test_server_reset( &direct );
        if (!proxy_active())
        {
            ULONGLONG t0 = GetTickCount64();
            ok( send_simple_req( WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, NULL, NULL,
                                 L"127.0.0.1", direct.port, L"/no-settings", FALSE ), "no settings failed\n" );
            ok( GetTickCount64() - t0 < 2000, "no settings waited too long for WPAD\n" );
            ok( direct.hits == 1, "expected direct hit with no settings\n" );
        }
        else
            skip( "default proxy active, skipping direct check for no-settings case\n" );

        /* 7g. PAC failover: SOCKS skipped, dead first entry -> live second entry;
         *     dead first entry -> DIRECT; dead with no DIRECT -> fails. */
        {
            int dead_port = get_dead_port();
            HINTERNET probe_ses = WinHttpOpen( L"winetest-probe2", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0 );
            WINHTTP_AUTOPROXY_OPTIONS opts = {0};
            WINHTTP_PROXY_INFO info = {0};
            BOOL can_pac;

            p2.dead_port = dead_port;
            p2.pac_proxy_port = p1.port;
            p2.pac_proxy_port2 = p2.port;
            swprintf( pac_urlW, ARRAY_SIZE(pac_urlW), L"http://127.0.0.1:%d/failover_live.pac", p2.port );
            opts.dwFlags = WINHTTP_AUTOPROXY_CONFIG_URL;
            opts.lpszAutoConfigUrl = pac_urlW;
            can_pac = probe_ses && WinHttpGetProxyForUrl( probe_ses, L"http://fo.invalid/probe", &opts, &info );
            if (can_pac)
            {
                GlobalFree( info.lpszProxy );
                GlobalFree( info.lpszProxyBypass );
            }
            if (probe_ses) WinHttpCloseHandle( probe_ses );

            if (!can_pac)
                skip( "jsproxy cannot execute failover PAC scripts here.\n" );
            else
            {
                HINTERNET ses, con, req;
                sprintf( pac_urlA, "http://127.0.0.1:%d/failover_live.pac", p2.port );
                write_ie_proxy_settings( 4, NULL, NULL, pac_urlA );
                proxy_test_server_reset( &p1 );
                ses = WinHttpOpen( L"winetest-fo", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, NULL, NULL, 0 );
                con = WinHttpConnect( ses, L"fo.invalid", 80, 0 );
                req = WinHttpOpenRequest( con, L"GET", L"/fo1", NULL, WINHTTP_NO_REFERER,
                                          WINHTTP_DEFAULT_ACCEPT_TYPES, 0 );
                ok( WinHttpSendRequest( req, NULL, 0, NULL, 0, 0, 0 ) && WinHttpReceiveResponse( req, NULL ),
                    "failover live req 1 failed\n" );
                WinHttpCloseHandle( req );
                req = WinHttpOpenRequest( con, L"GET", L"/fo2", NULL, WINHTTP_NO_REFERER,
                                          WINHTTP_DEFAULT_ACCEPT_TYPES, 0 );
                ok( WinHttpSendRequest( req, NULL, 0, NULL, 0, 0, 0 ) && WinHttpReceiveResponse( req, NULL ),
                    "failover live req 2 failed\n" );
                WinHttpCloseHandle( req );
                WinHttpCloseHandle( con );
                WinHttpCloseHandle( ses );
                ok( p1.hits == 2, "expected 2 hits on live fallback proxy, got %ld\n", p1.hits );

                sprintf( pac_urlA, "http://127.0.0.1:%d/failover_direct.pac", p2.port );
                write_ie_proxy_settings( 4, NULL, NULL, pac_urlA );
                proxy_test_server_reset( &direct );
                /* a loopback destination never asks the script: the error tells which way a name that does not exist went */
                ses = WinHttpOpen( L"winetest-fo", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, NULL, NULL, 0 );
                con = WinHttpConnect( ses, L"fo-direct.invalid", 80, 0 );
                req = WinHttpOpenRequest( con, L"GET", L"/", NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0 );
                SetLastError( 0xdeadbeef );
                ok( !WinHttpSendRequest( req, NULL, 0, NULL, 0, 0, 0 ) && GetLastError() == ERROR_WINHTTP_NAME_NOT_RESOLVED,
                    "dead proxy, then DIRECT: got %lu\n", GetLastError() );
                WinHttpCloseHandle( req );
                WinHttpCloseHandle( con );
                WinHttpCloseHandle( ses );

                sprintf( pac_urlA, "http://127.0.0.1:%d/failover_nodirect.pac", p2.port );
                write_ie_proxy_settings( 4, NULL, NULL, pac_urlA );
                proxy_test_server_reset( &direct );
                ses = WinHttpOpen( L"winetest-fo", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, NULL, NULL, 0 );
                con = WinHttpConnect( ses, L"fo-nodirect.invalid", 80, 0 );
                req = WinHttpOpenRequest( con, L"GET", L"/", NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0 );
                SetLastError( 0xdeadbeef );
                ok( !WinHttpSendRequest( req, NULL, 0, NULL, 0, 0, 0 ) && GetLastError() == ERROR_WINHTTP_CANNOT_CONNECT,
                    "dead proxy without DIRECT: got %lu\n", GetLastError() );
                WinHttpCloseHandle( req );
                WinHttpCloseHandle( con );
                WinHttpCloseHandle( ses );
                /* and one on this machine is reached without the script's dead proxy */
                ok( send_simple_req( WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, NULL, NULL,
                                     L"127.0.0.1", direct.port, L"/pac-loopback", FALSE ) && direct.hits == 1,
                    "a loopback destination went to the script's proxy (%ld hits)\n", direct.hits );
            }
        }
    }

    if (had_saved)
    {
        if (!RegCreateKeyExW( HKEY_CURRENT_USER, ConnectionsW, 0, NULL, 0, KEY_WRITE, NULL, &key, NULL ))
        {
            RegSetValueExW( key, DefaultConnectionSettingsW, 0, saved_type, saved, saved_len );
            RegCloseKey( key );
        }
    }
    else
        delete_ie_proxy_settings();
    free( saved );

done:
    proxy_test_server_stop( &p1, t1 );
    proxy_test_server_stop( &p2, t2 );
    proxy_test_server_stop( &direct, td );
}

struct cut_server
{
    SOCKET s;
    const char *reply;
    BOOL reset;
};

static DWORD CALLBACK cut_server_thread( void *arg )
{
    struct cut_server *srv = arg;
    struct linger linger = { 1, 0 };
    char buf[1024];
    int len = 0, ret;
    SOCKET c;

    c = accept( srv->s, NULL, NULL );
    if (c == INVALID_SOCKET) return 1;
    while (len < sizeof(buf) - 1 && (ret = recv( c, buf + len, sizeof(buf) - 1 - len, 0 )) > 0)
    {
        len += ret;
        buf[len] = 0;
        if (strstr( buf, "\r\n\r\n" )) break;
    }
    send( c, srv->reply, strlen( srv->reply ), 0 );
    if (srv->reset)
    {
        Sleep( 300 ); /* the client has read this much when the connection is reset */
        setsockopt( c, SOL_SOCKET, SO_LINGER, (char *)&linger, sizeof(linger) );
    }
    else shutdown( c, SD_SEND );
    closesocket( c );
    return 0;
}

static void test_reset_in_headers(void)
{
    static const char *replies[] =
    {
        "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nX-Hal",
        "HTTP/1.1 200 OK\r\nContent-Encoding: gzip\r\nX-Hal",
        "HTTP/1.1 200 OK\r\nX-Whole: 1\r\nX-Hal",
        "HTTP/1.1 200 OK\r\nX-Whole: 1\r\n",
        "HTTP/1.1 200",
    };
    DWORD decompression = WINHTTP_DECOMPRESSION_FLAG_ALL, count, total;
    HINTERNET ses, con, req;
    struct sockaddr_in addr;
    struct cut_server srv;
    unsigned int i;
    HANDLE thread;
    WSADATA data;
    char buf[512];
    BOOL ret;
    int len;

    WSAStartup( MAKEWORD(2,2), &data );
    for (i = 0; i < ARRAY_SIZE(replies); i++)
    {
        winetest_push_context( "%u", i );
        srv.reply = replies[i];
        srv.reset = i != 3;
        srv.s = socket( AF_INET, SOCK_STREAM, 0 );
        memset( &addr, 0, sizeof(addr) );
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl( INADDR_LOOPBACK );
        len = sizeof(addr);
        ret = !bind( srv.s, (struct sockaddr *)&addr, sizeof(addr) ) && !listen( srv.s, 1 ) &&
              !getsockname( srv.s, (struct sockaddr *)&addr, &len );
        ok( ret, "no server, error %d\n", WSAGetLastError() );
        thread = CreateThread( NULL, 0, cut_server_thread, &srv, 0, NULL );

        ses = WinHttpOpen( L"winetest", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0 );
        ok( ses != NULL, "got %lu\n", GetLastError() );
        WinHttpSetOption( ses, WINHTTP_OPTION_DECOMPRESSION, &decompression, sizeof(decompression) );
        con = WinHttpConnect( ses, L"127.0.0.1", ntohs( addr.sin_port ), 0 );
        ok( con != NULL, "got %lu\n", GetLastError() );
        req = WinHttpOpenRequest( con, L"GET", L"/", NULL, NULL, NULL, 0 );
        ok( req != NULL, "got %lu\n", GetLastError() );
        ret = WinHttpSendRequest( req, NULL, 0, NULL, 0, 0, 0 );
        ok( ret, "got %lu\n", GetLastError() );

        ret = WinHttpReceiveResponse( req, NULL );
        if (!srv.reset)
            ok( !ret, "received a response without the terminating blank line\n" );
        for (total = 0; ret; total += count)
        {
            count = 0;
            ret = WinHttpReadData( req, buf, sizeof(buf), &count );
            if (!count || total > 65536) break;
        }
        ok( !total, "got %lu bytes of a body that never came\n", total );

        WinHttpCloseHandle( req );
        WinHttpCloseHandle( con );
        WinHttpCloseHandle( ses );
        WaitForSingleObject( thread, 10000 );
        CloseHandle( thread );
        closesocket( srv.s );
        winetest_pop_context();
    }
    WSACleanup();
}

START_TEST (winhttp)
{
    struct server_info si;
    HANDLE thread;
    DWORD ret;
    HMODULE mod = GetModuleHandleA("winhttp.dll");

    pWinHttpWebSocketClose = (void *)GetProcAddress(mod, "WinHttpWebSocketClose");
    pWinHttpWebSocketCompleteUpgrade = (void *)GetProcAddress(mod, "WinHttpWebSocketCompleteUpgrade");
    pWinHttpWebSocketQueryCloseStatus = (void *)GetProcAddress(mod, "WinHttpWebSocketQueryCloseStatus");
    pWinHttpWebSocketSend = (void *)GetProcAddress(mod, "WinHttpWebSocketSend");
    pWinHttpWebSocketShutdown = (void *)GetProcAddress(mod, "WinHttpWebSocketShutdown");
    pWinHttpWebSocketReceive = (void *)GetProcAddress(mod, "WinHttpWebSocketReceive");

    test_reset_in_headers();
    test_WinHttpOpenRequest();
    test_WinHttpSendRequest();
    test_connect_error();
    test_WinHttpTimeFromSystemTime();
    test_WinHttpTimeToSystemTime();
    test_WinHttpAddHeaders();
    test_secure_connection();
    test_client_cert_authentication();
    test_request_parameter_defaults();
    test_WinHttpQueryOption();
    test_set_default_proxy_config();
    test_empty_headers_param();
    test_timeouts();
    test_resolve_timeout();
    test_credentials();
    test_credentials_redirect();
    test_cookies_redirect();
    test_connection_login();
    test_IWinHttpRequest_Invoke();
    test_WinHttpDetectAutoProxyConfigUrl();
    test_WinHttpGetIEProxyConfigForCurrentUser();
    test_chunked_read();
    test_max_http_automatic_redirects();
    test_decompression();
    test_recursive_async();

    si.event = CreateEventW(NULL, 0, 0, NULL);
    si.port = 7532;
    thread = CreateThread(NULL, 0, server_thread, &si, 0, NULL);
    ok(thread != NULL, "failed to create thread %lu\n", GetLastError());

    ret = WaitForSingleObject(si.event, 10000);
    ok(ret == WAIT_OBJECT_0, "failed to start winhttp test server %lu\n", GetLastError());
    if (ret != WAIT_OBJECT_0)
    {
        CloseHandle(thread);
        return;
    }

    test_IWinHttpRequest(si.port);
    test_connection_info(si.port);
    test_basic_request(si.port, NULL, L"/basic");
    test_basic_request(si.port, L"PUT", L"/test");
    test_chunked_request(si.port);
    test_chunked_eof(si.port);
    test_gzip_large_and_keepalive(si.port);
    test_no_headers(si.port);
    test_no_content(si.port);
    test_head_request(si.port);
    test_not_modified(si.port);
    test_basic_authentication(si.port);
    test_multi_authentication(si.port);
    test_large_data_authentication(si.port);
    test_bad_header(si.port);
    test_multiple_reads(si.port);
    test_cookies(si.port);
    test_request_path_escapes(si.port);
    test_passport_auth(si.port);
    test_websocket(si.port);
    test_redirect(si.port, L"/redirect-temp", L"temporary");
    test_redirect(si.port, L"/redirect-perm", L"permanent");
    test_WinHttpGetProxyForUrl(si.port);
    test_proxy_routing();
    test_connection_cache(si.port);

    /* send the basic request again to shutdown the server thread */
    test_basic_request(si.port, NULL, L"/quit");

    WaitForSingleObject(thread, 3000);
    CloseHandle(thread);
}
